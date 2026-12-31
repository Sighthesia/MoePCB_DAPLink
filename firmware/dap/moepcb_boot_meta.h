#ifndef MOEPCB_BOOT_META_H
#define MOEPCB_BOOT_META_H

#include <stdint.h>

/* CH32V208WBU6 480 KiB Flash partition map (0x08000000 .. 0x08077FFF):
 *
 *   0x08000000 .. 0x08003FFF  ( 16 KiB,  4 pages)  Bootloader (USB HID DFU + swap)
 *   0x08004000 .. 0x0803BFFF  (224 KiB, 56 pages)  Slot A (Active application)
 *   0x0803C000 .. 0x08073FFF  (224 KiB, 56 pages)  Slot B (OTA staging area)
 *   0x08074000 .. 0x08075FFF  (  8 KiB,  2 pages)  Reserved (future BLE SNV)
 *   0x08076000 .. 0x08076FFF  (  4 KiB,  1 page )  OTA Metadata (moepcb_boot_meta_t)
 *   0x08077000 .. 0x08077FFF  (  4 KiB,  1 page )  Config Store (cirno_config_t)
 *
 * Total = 480 KiB (0x78000). All flash programming uses the 0x08000000 alias
 * window (CH32V20x FLASH->ADDR ignores 0x00000000 addresses). Execution uses
 * the 0x00000000 alias (Slot A entry = 0x00004000).
 */

#define MOEPCB_FLASH_BASE_ALIAS     0x08000000U
#define MOEPCB_FLASH_TOTAL_SIZE     0x00078000U /* 480 KiB */
#define MOEPCB_FLASH_PAGE_SIZE      0x00001000U /* 4 KiB standard erase page */

#define MOEPCB_BOOT_ADDR            0x08000000U
#define MOEPCB_BOOT_SIZE            0x00004000U /* 16 KiB */

#define MOEPCB_SLOT_A_EXEC_ADDR     0x00004000U
#define MOEPCB_SLOT_A_ADDR          0x08004000U
#define MOEPCB_SLOT_A_SIZE          0x00038000U /* 224 KiB */

#define MOEPCB_SLOT_B_ADDR          0x0803C000U
#define MOEPCB_SLOT_B_SIZE          0x00038000U /* 224 KiB */

#define MOEPCB_BOOT_META_ADDR       0x08076000U
#define MOEPCB_BOOT_CONFIG_ADDR     0x08077000U

/* 16-byte RAM mailbox at the very top of 64 KiB SRAM (0x2000FFF0..0x2000FFFF).
 * Both Link_bootloader.ld and Link_ble_app.ld stop their stack at 0x2000FFF0
 * so this mailbox survives NVIC_SystemReset() untouched. */
#define MOEPCB_BOOT_MAILBOX_ADDR    0x2000FFF0U
#define MOEPCB_BOOT_MAILBOX_DFU     0xB00710ADU
#define MOEPCB_BOOT_MAILBOX_DFU_INV 0x4FF8EF52U /* ~MOEPCB_BOOT_MAILBOX_DFU */

typedef struct {
    volatile uint32_t magic;
    volatile uint32_t magic_inv;
    volatile uint32_t arg0;
    volatile uint32_t arg1;
} moepcb_boot_mailbox_t;

/* Board identity codes (prevents flashing Cirno firmware onto Reimu or vice versa). */
#define MOEPCB_BOARD_ID_CIRNO       1U
#define MOEPCB_BOARD_ID_REIMU       2U

#if defined(BOARD_REIMU)
#define MOEPCB_THIS_BOARD_ID        MOEPCB_BOARD_ID_REIMU
#else
#define MOEPCB_THIS_BOARD_ID        MOEPCB_BOARD_ID_CIRNO
#endif

/* OTA Metadata record stored at MOEPCB_BOOT_META_ADDR (32 bytes, gap-free). */
#define MOEPCB_BOOT_META_MAGIC      0x4D4F4542U /* "MOEB" */
#define MOEPCB_BOOT_META_VERSION    1U

#define MOEPCB_OTA_STATE_IDLE       0U
#define MOEPCB_OTA_STATE_PENDING    1U /* Slot B staged & verified; bootloader must copy B -> A */
#define MOEPCB_OTA_STATE_CONFIRMED  2U /* Slot A updated & verified */
#define MOEPCB_OTA_STATE_FAILED     3U /* Last swap failed (e.g. Slot B CRC mismatch) */

typedef struct {
    uint32_t magic;       /* MOEPCB_BOOT_META_MAGIC */
    uint16_t version;     /* MOEPCB_BOOT_META_VERSION */
    uint16_t size;        /* sizeof(moepcb_boot_meta_t) == 32 */
    uint32_t meta_crc32;  /* CRC-32 over this struct with meta_crc32 == 0 */
    uint8_t  state;       /* MOEPCB_OTA_STATE_* */
    uint8_t  board_id;    /* MOEPCB_BOARD_ID_* */
    uint8_t  attempts;    /* Swap attempt counter */
    uint8_t  reserved0;
    uint32_t image_size;  /* Firmware byte length (<= MOEPCB_SLOT_A_SIZE) */
    uint32_t image_crc32; /* IEEE 802.3 CRC-32 of the firmware binary */
    uint32_t sequence;    /* Monotonic update counter */
    uint32_t reserved1;
} moepcb_boot_meta_t;

typedef char moepcb_boot_meta_size_check[
    (sizeof(moepcb_boot_meta_t) == 32U) ? 1 : -1];

/* Flash HAL abstraction (implemented by real CH32V20x flash driver on target,
 * or by an in-memory 480 KiB array in desktop host unit tests). */
typedef struct {
    int (*read)(uint32_t addr, uint8_t *out, uint32_t len);
    int (*erase_page)(uint32_t page_addr);
    int (*program_word)(uint32_t addr, uint32_t word);
    /* Optional fast 256-byte (64-word) page program; NULL falls back to program_word. */
    int (*program_page_fast)(uint32_t page_addr, const uint32_t *words64);
} moepcb_flash_ops_t;

/* Default hardware flash ops (CH32V20x PFIC-masked FLASH_ErasePage/ProgramWord). */
const moepcb_flash_ops_t *MoEPCB_BootDefaultFlashOps(void);

/* Shared IEEE 802.3 CRC-32 helpers (table-free, small flash footprint). */
uint32_t MoEPCB_Crc32Init(void);
uint32_t MoEPCB_Crc32Update(uint32_t crc, const uint8_t *data, uint32_t len);
uint32_t MoEPCB_Crc32Final(uint32_t crc);
uint32_t MoEPCB_Crc32Flash(const moepcb_flash_ops_t *ops, uint32_t addr, uint32_t len);

#endif /* MOEPCB_BOOT_META_H */
