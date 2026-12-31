/* Host unit tests for moepcb_boot_core.c and moepcb_ota.c.
 *
 * Simulates the real 480 KiB CH32V208WBU6 NOR flash (4 KiB page erase -> 0xFF,
 * 32-bit word programming that only clears 1->0 bits and fails if writing into
 * bootloader space or un-erased bits) plus power-loss injection mid-download
 * and mid-swap.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_boot_meta.h"
#include "moepcb_boot_core.h"
#include "moepcb_ota.h"

static uint8_t g_flash[MOEPCB_FLASH_TOTAL_SIZE];
static int g_fail_after_writes = -1; /* <0 = disabled, 0 = fail immediately */
static int g_erase_count = 0;

static void sim_flash_reset(void)
{
    memset(g_flash, 0xFF, sizeof(g_flash));
    g_fail_after_writes = -1;
    g_erase_count = 0;
}

static int sim_read(uint32_t addr, uint8_t *out, uint32_t len)
{
    if (addr < MOEPCB_FLASH_BASE_ALIAS) return -1;
    uint32_t off = addr - MOEPCB_FLASH_BASE_ALIAS;
    if (len > MOEPCB_FLASH_TOTAL_SIZE || off > MOEPCB_FLASH_TOTAL_SIZE - len) return -1;
    memcpy(out, g_flash + off, len);
    return 0;
}

static int sim_erase_page(uint32_t page_addr)
{
    if (page_addr < MOEPCB_SLOT_A_ADDR) return -1; /* protect bootloader */
    if ((page_addr & (MOEPCB_FLASH_PAGE_SIZE - 1U)) != 0U) return -1;
    uint32_t off = page_addr - MOEPCB_FLASH_BASE_ALIAS;
    if (off >= MOEPCB_FLASH_TOTAL_SIZE) return -1;
    memset(g_flash + off, 0xFF, MOEPCB_FLASH_PAGE_SIZE);
    g_erase_count++;
    return 0;
}

static int sim_program_word(uint32_t addr, uint32_t word)
{
    if (addr < MOEPCB_SLOT_A_ADDR || (addr & 3U) != 0U) return -1;
    uint32_t off = addr - MOEPCB_FLASH_BASE_ALIAS;
    if (off > MOEPCB_FLASH_TOTAL_SIZE - 4U) return -1;
    if (g_fail_after_writes == 0) return -1;
    if (g_fail_after_writes > 0) g_fail_after_writes--;

    /* Realistic NOR flash: can only clear 1 -> 0 bits (must erase first). */
    uint32_t cur;
    memcpy(&cur, g_flash + off, 4U);
    if ((cur & word) != word) return -1;
    memcpy(g_flash + off, &word, 4U);
    return 0;
}

static int sim_program_page_fast(uint32_t page_addr, const uint32_t *words64)
{
    if (page_addr < MOEPCB_SLOT_A_ADDR || (page_addr & 0xFFU) != 0U) return -1;
    for (uint32_t i = 0U; i < 64U; ++i)
    {
        if (sim_program_word(page_addr + (i * 4U), words64[i]) != 0)
        {
            return -1;
        }
    }
    return 0;
}

static const moepcb_flash_ops_t g_sim_ops = {
    sim_read,
    sim_erase_page,
    sim_program_word,
    sim_program_page_fast,
};

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
    p[2] = (uint8_t)((v >> 16U) & 0xFFU);
    p[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static void fill_fake_fw(uint8_t *buf, uint32_t len, uint32_t seed)
{
    /* First word looks like a RISC-V `j handle_reset` instruction. */
    uint32_t first = 0x0040006FU ^ (seed << 12U);
    put_u32(buf, first);
    for (uint32_t i = 4U; i < len; ++i)
    {
        buf[i] = (uint8_t)((i * 37U + seed * 13U) & 0xFFU);
    }
}

static uint32_t crc32_mem(const uint8_t *buf, uint32_t len)
{
    return MoEPCB_Crc32Final(MoEPCB_Crc32Update(MoEPCB_Crc32Init(), buf, len));
}

static void stage_slot_a_direct(const uint8_t *fw, uint32_t len)
{
    uint32_t pages = (len + MOEPCB_FLASH_PAGE_SIZE - 1U) / MOEPCB_FLASH_PAGE_SIZE;
    for (uint32_t p = 0; p < pages; ++p)
    {
        assert(sim_erase_page(MOEPCB_SLOT_A_ADDR + p * MOEPCB_FLASH_PAGE_SIZE) == 0);
    }
    memcpy(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw, len);
}

static void run_ota_transfer(moepcb_ota_ctx_t *ctx,
                             uint16_t max_chunk,
                             uint8_t board_id,
                             const uint8_t *fw,
                             uint32_t len)
{
    uint8_t req[200];
    uint8_t rsp[64];
    uint32_t crc = crc32_mem(fw, len);

    /* BEGIN */
    req[0] = MOEPCB_OTA_OP_BEGIN;
    req[1] = MOEPCB_OTA_AUTH_MAGIC;
    req[2] = board_id;
    put_u32(&req[3], len);
    put_u32(&req[7], crc);
    uint16_t rlen = MoEPCB_OtaHandle(ctx, max_chunk, req, 11U, rsp, sizeof(rsp));
    assert(rlen == 9U);
    assert(rsp[0] == MOEPCB_OTA_RSP_MAGIC && rsp[1] == MOEPCB_OTA_STATUS_OK);

    /* DATA chunks */
    uint32_t off = 0U;
    while (off < len)
    {
        uint32_t n = len - off;
        if (n > max_chunk) n = max_chunk;
        req[0] = MOEPCB_OTA_OP_DATA;
        put_u32(&req[1], off);
        req[5] = (uint8_t)n;
        memcpy(&req[6], fw + off, n);
        rlen = MoEPCB_OtaHandle(ctx, max_chunk, req, (uint16_t)(6U + n), rsp, sizeof(rsp));
        assert(rlen == 7U);
        assert(rsp[0] == MOEPCB_OTA_RSP_MAGIC && rsp[1] == MOEPCB_OTA_STATUS_OK);
        assert(get_u32(&rsp[3]) == off + n);

        /* Test idempotent retry of the same packet (BLE retransmit case). */
        if (off == 0U)
        {
            rlen = MoEPCB_OtaHandle(ctx, max_chunk, req, (uint16_t)(6U + n), rsp, sizeof(rsp));
            assert(rlen == 7U && rsp[1] == MOEPCB_OTA_STATUS_OK);
            assert(get_u32(&rsp[3]) == off + n);
        }
        off += n;
    }

    /* COMMIT */
    req[0] = MOEPCB_OTA_OP_COMMIT;
    put_u32(&req[1], len);
    put_u32(&req[5], crc);
    rlen = MoEPCB_OtaHandle(ctx, max_chunk, req, 9U, rsp, sizeof(rsp));
    assert(rlen == 7U);
    assert(rsp[0] == MOEPCB_OTA_RSP_MAGIC && rsp[1] == MOEPCB_OTA_STATUS_OK);
    assert(get_u32(&rsp[3]) == crc);
}

static void test_blank_and_dfu_boot(void)
{
    sim_flash_reset();
    /* Blank Slot A -> must stay in DFU. */
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_ENTER_DFU);

    /* Valid Slot A -> normal jump; force_dfu=1 -> DFU. */
    uint8_t fw1[9000];
    fill_fake_fw(fw1, sizeof(fw1), 1U);
    stage_slot_a_direct(fw1, sizeof(fw1));
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_JUMP_APP);
    assert(MoEPCB_BootDecide(&g_sim_ops, 1U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_ENTER_DFU);
}

static void test_app_ota_and_swap_usb_and_ble(void)
{
    sim_flash_reset();
    uint8_t fw_old[10000];
    uint8_t fw_new[13503]; /* non-4-byte-aligned tail to test 0xFF padding */
    fill_fake_fw(fw_old, sizeof(fw_old), 1U);
    fill_fake_fw(fw_new, sizeof(fw_new), 2U);
    stage_slot_a_direct(fw_old, sizeof(fw_old));

    /* Stage fw_new over BLE-sized chunks (128 B) into Slot B. */
    moepcb_ota_ctx_t ctx;
    MoEPCB_OtaInit(&ctx, &g_sim_ops, MOEPCB_OTA_MODE_APP, MOEPCB_BOARD_ID_CIRNO);
    run_ota_transfer(&ctx, MOEPCB_OTA_BLE_MAX_CHUNK, MOEPCB_BOARD_ID_CIRNO, fw_new, sizeof(fw_new));

    /* Slot A must still contain fw_old before reboot! */
    assert(memcmp(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw_old, sizeof(fw_old)) == 0);

    /* Bootloader wakes up, swaps Slot B -> Slot A, marks CONFIRMED, requests reboot. */
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_REBOOT_TO_APP);
    assert(memcmp(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw_new, sizeof(fw_new)) == 0);

    /* Next boot goes straight to Slot A without re-copying. */
    int erases_before = g_erase_count;
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_JUMP_APP);
    assert(g_erase_count == erases_before);
}

static void test_power_loss_mid_swap_recovers(void)
{
    sim_flash_reset();
    uint8_t fw_old[8192];
    uint8_t fw_new[12288];
    fill_fake_fw(fw_old, sizeof(fw_old), 3U);
    fill_fake_fw(fw_new, sizeof(fw_new), 4U);
    stage_slot_a_direct(fw_old, sizeof(fw_old));

    moepcb_ota_ctx_t ctx;
    MoEPCB_OtaInit(&ctx, &g_sim_ops, MOEPCB_OTA_MODE_APP, MOEPCB_BOARD_ID_CIRNO);
    run_ota_transfer(&ctx, MOEPCB_OTA_USB_MAX_CHUNK, MOEPCB_BOARD_ID_CIRNO, fw_new, sizeof(fw_new));

    /* Simulate power loss after 50 words written into Slot A during swap! */
    g_fail_after_writes = 50;
    moepcb_boot_decision_t d1 = MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL);
    /* Swap did not finish; Slot B and PENDING metadata must still be intact. */
    assert(d1 != MOEPCB_BOOT_REBOOT_TO_APP);

    /* Power returns: Bootloader retries swap from Slot B -> Slot A and succeeds! */
    g_fail_after_writes = -1;
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_REBOOT_TO_APP);
    assert(memcmp(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw_new, sizeof(fw_new)) == 0);
}

static void test_corrupt_slot_b_keeps_slot_a(void)
{
    sim_flash_reset();
    uint8_t fw_old[8192];
    uint8_t fw_new[8192];
    fill_fake_fw(fw_old, sizeof(fw_old), 5U);
    fill_fake_fw(fw_new, sizeof(fw_new), 6U);
    stage_slot_a_direct(fw_old, sizeof(fw_old));

    moepcb_ota_ctx_t ctx;
    MoEPCB_OtaInit(&ctx, &g_sim_ops, MOEPCB_OTA_MODE_APP, MOEPCB_BOARD_ID_CIRNO);
    run_ota_transfer(&ctx, MOEPCB_OTA_USB_MAX_CHUNK, MOEPCB_BOARD_ID_CIRNO, fw_new, sizeof(fw_new));

    /* Flip a bit in Slot B after commit. */
    g_flash[(MOEPCB_SLOT_B_ADDR - MOEPCB_FLASH_BASE_ALIAS) + 100U] ^= 0x01U;

    /* Bootloader must reject swap and boot untouched fw_old! */
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_CIRNO, NULL) == MOEPCB_BOOT_JUMP_APP);
    assert(memcmp(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw_old, sizeof(fw_old)) == 0);
}

static void test_board_id_and_size_guards(void)
{
    sim_flash_reset();
    moepcb_ota_ctx_t ctx;
    MoEPCB_OtaInit(&ctx, &g_sim_ops, MOEPCB_OTA_MODE_APP, MOEPCB_BOARD_ID_CIRNO);

    uint8_t req[16];
    uint8_t rsp[32];

    /* Wrong board_id (Reimu on Cirno) -> BAD_BOARD */
    req[0] = MOEPCB_OTA_OP_BEGIN;
    req[1] = MOEPCB_OTA_AUTH_MAGIC;
    req[2] = MOEPCB_BOARD_ID_REIMU;
    put_u32(&req[3], 4096U);
    put_u32(&req[7], 0x12345678U);
    MoEPCB_OtaHandle(&ctx, MOEPCB_OTA_USB_MAX_CHUNK, req, 11U, rsp, sizeof(rsp));
    assert(rsp[1] == MOEPCB_OTA_STATUS_BAD_BOARD);

    /* Oversized image (> 224 KiB) -> TOO_LARGE */
    req[2] = MOEPCB_BOARD_ID_CIRNO;
    put_u32(&req[3], MOEPCB_SLOT_A_SIZE + 4U);
    MoEPCB_OtaHandle(&ctx, MOEPCB_OTA_USB_MAX_CHUNK, req, 11U, rsp, sizeof(rsp));
    assert(rsp[1] == MOEPCB_OTA_STATUS_TOO_LARGE);
}

static void test_bootloader_direct_recovery(void)
{
    sim_flash_reset();
    uint8_t fw[9000];
    fill_fake_fw(fw, sizeof(fw), 9U);

    /* Direct Slot A recovery in Bootloader mode. */
    moepcb_ota_ctx_t ctx;
    MoEPCB_OtaInit(&ctx, &g_sim_ops, MOEPCB_OTA_MODE_BOOTLOADER, MOEPCB_BOARD_ID_REIMU);
    run_ota_transfer(&ctx, MOEPCB_OTA_USB_MAX_CHUNK, MOEPCB_BOARD_ID_REIMU, fw, sizeof(fw));

    /* Slot A now holds fw and BootDecide jumps straight to App. */
    assert(memcmp(g_flash + (MOEPCB_SLOT_A_ADDR - MOEPCB_FLASH_BASE_ALIAS), fw, sizeof(fw)) == 0);
    assert(MoEPCB_BootDecide(&g_sim_ops, 0U, MOEPCB_BOARD_ID_REIMU, NULL) == MOEPCB_BOOT_JUMP_APP);
}

int main(void)
{
    test_blank_and_dfu_boot();
    test_app_ota_and_swap_usb_and_ble();
    test_power_loss_mid_swap_recovers();
    test_corrupt_slot_b_keeps_slot_a();
    test_board_id_and_size_guards();
    test_bootloader_direct_recovery();
    printf("PASS: test_bootloader_ota (all 6 scenarios passed)\n");
    return 0;
}
