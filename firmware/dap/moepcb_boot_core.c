#include "moepcb_boot_core.h"

#include <stddef.h>

#if !defined(MOEPCB_OTA_HOST_TEST)
#include "ch32v20x.h"
#include "ch32v20x_flash.h"
#define BOOT_IWDG_RELOAD() (IWDG->CTLR = 0xAAAAU)
#else
#define BOOT_IWDG_RELOAD() ((void)0)
#endif

#if defined(__riscv)
#define BOOT_FENCE_I() __asm volatile ("fence.i" ::)
#else
#define BOOT_FENCE_I() ((void)0)
#endif

/* ---- CRC-32 (IEEE 802.3, table-free) ------------------------------------- */

uint32_t MoEPCB_Crc32Init(void)
{
    return 0xFFFFFFFFU;
}

uint32_t MoEPCB_Crc32Update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    uint8_t bit;

    for (i = 0U; i < len; ++i)
    {
        crc ^= (uint32_t)data[i];
        for (bit = 0U; bit < 8U; ++bit)
        {
            if ((crc & 1U) != 0U)
            {
                crc = (crc >> 1) ^ 0xEDB88320U;
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

uint32_t MoEPCB_Crc32Final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

uint32_t MoEPCB_Crc32Flash(const moepcb_flash_ops_t *ops, uint32_t addr, uint32_t len)
{
    uint8_t buf[64];
    uint32_t crc = MoEPCB_Crc32Init();
    uint32_t offset = 0U;

    while (offset < len)
    {
        uint32_t chunk = len - offset;
        if (chunk > (uint32_t)sizeof(buf))
        {
            chunk = (uint32_t)sizeof(buf);
        }
        if (ops->read(addr + offset, buf, chunk) != 0)
        {
            return 0U;
        }
        crc = MoEPCB_Crc32Update(crc, buf, chunk);
        offset += chunk;
        if ((offset & 0x0FFFU) == 0U)
        {
            BOOT_IWDG_RELOAD();
        }
    }
    return MoEPCB_Crc32Final(crc);
}

/* ---- Hardware CH32V20x Flash Ops ----------------------------------------- */

#if !defined(MOEPCB_OTA_HOST_TEST)

static void boot_irq_mask(uint32_t saved[8])
{
    uint32_t i;
    for (i = 0U; i < 8U; ++i)
    {
        saved[i] = NVIC->ISR[i];
    }
    for (i = 0U; i < 8U; ++i)
    {
        NVIC->IRER[i] = 0xFFFFFFFFU;
    }
    BOOT_FENCE_I();
}

static void boot_irq_restore(const uint32_t saved[8])
{
    uint32_t i;
    for (i = 0U; i < 8U; ++i)
    {
        if (saved[i] != 0U)
        {
            NVIC->IENR[i] = saved[i];
        }
    }
    BOOT_FENCE_I();
}

static int hw_flash_read(uint32_t addr, uint8_t *out, uint32_t len)
{
    const volatile uint8_t *src = (const volatile uint8_t *)addr;
    uint32_t i;
    if ((addr < MOEPCB_FLASH_BASE_ALIAS) ||
        (len > MOEPCB_FLASH_TOTAL_SIZE) ||
        ((addr - MOEPCB_FLASH_BASE_ALIAS) > (MOEPCB_FLASH_TOTAL_SIZE - len)))
    {
        return -1;
    }
    for (i = 0U; i < len; ++i)
    {
        out[i] = src[i];
    }
    return 0;
}

static int hw_flash_erase_page(uint32_t page_addr)
{
    uint32_t saved[8];
    FLASH_Status st;

    /* Never allow erasing the bootloader region itself (0x08000000..0x08003FFF). */
    if ((page_addr < MOEPCB_SLOT_A_ADDR) ||
        ((page_addr & (MOEPCB_FLASH_PAGE_SIZE - 1U)) != 0U) ||
        ((page_addr - MOEPCB_FLASH_BASE_ALIAS) >= MOEPCB_FLASH_TOTAL_SIZE))
    {
        return -1;
    }

    boot_irq_mask(saved);
    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);
    st = FLASH_ErasePage(page_addr);
    FLASH_Lock();
    boot_irq_restore(saved);

    return (st == FLASH_COMPLETE) ? 0 : -1;
}

static int hw_flash_program_word(uint32_t addr, uint32_t word)
{
    uint32_t saved[8];
    FLASH_Status st;

    /* Never allow writing into the bootloader region itself. */
    if ((addr < MOEPCB_SLOT_A_ADDR) ||
        ((addr & 3U) != 0U) ||
        ((addr - MOEPCB_FLASH_BASE_ALIAS) > (MOEPCB_FLASH_TOTAL_SIZE - 4U)))
    {
        return -1;
    }

    boot_irq_mask(saved);
    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);
    st = FLASH_ProgramWord(addr, word);
    FLASH_Lock();
    boot_irq_restore(saved);

    if (st != FLASH_COMPLETE)
    {
        return -1;
    }
    if ((*(const volatile uint32_t *)addr) != word)
    {
        return -1;
    }
    return 0;
}

static int hw_flash_program_page_fast(uint32_t page_addr, const uint32_t *words64)
{
    uint32_t saved[8];
    uint32_t buf[64];
    uint32_t i;

    /* Never allow writing into the bootloader region itself; require 256 B alignment. */
    if ((page_addr < MOEPCB_SLOT_A_ADDR) ||
        ((page_addr & 0xFFU) != 0U) ||
        ((page_addr - MOEPCB_FLASH_BASE_ALIAS) > (MOEPCB_FLASH_TOTAL_SIZE - 256U)))
    {
        return -1;
    }

    for (i = 0U; i < 64U; ++i)
    {
        buf[i] = words64[i];
    }

    BOOT_IWDG_RELOAD();
    boot_irq_mask(saved);
    FLASH_Unlock_Fast();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);
    FLASH_ProgramPage_Fast(page_addr, buf);
    FLASH_Lock_Fast();
    boot_irq_restore(saved);
    BOOT_IWDG_RELOAD();

    for (i = 0U; i < 64U; ++i)
    {
        if ((*(const volatile uint32_t *)(page_addr + (i * 4U))) != buf[i])
        {
            return -1;
        }
    }
    return 0;
}

static const moepcb_flash_ops_t g_hw_flash_ops = {
    hw_flash_read,
    hw_flash_erase_page,
    hw_flash_program_word,
    hw_flash_program_page_fast,
};

const moepcb_flash_ops_t *MoEPCB_BootDefaultFlashOps(void)
{
    return &g_hw_flash_ops;
}

#endif /* !MOEPCB_OTA_HOST_TEST */

/* ---- Metadata Load/Save -------------------------------------------------- */

static uint32_t meta_compute_crc(const moepcb_boot_meta_t *meta)
{
    moepcb_boot_meta_t copy = *meta;
    copy.meta_crc32 = 0U;
    return MoEPCB_Crc32Final(
        MoEPCB_Crc32Update(MoEPCB_Crc32Init(),
                           (const uint8_t *)&copy,
                           (uint32_t)sizeof(copy)));
}

void MoEPCB_BootMetaDefaults(moepcb_boot_meta_t *out)
{
    uint8_t *p = (uint8_t *)out;
    uint32_t i;

    if (out == NULL)
    {
        return;
    }
    for (i = 0U; i < (uint32_t)sizeof(*out); ++i)
    {
        p[i] = 0U;
    }
    out->magic    = MOEPCB_BOOT_META_MAGIC;
    out->version  = MOEPCB_BOOT_META_VERSION;
    out->size     = (uint16_t)sizeof(moepcb_boot_meta_t);
    out->state    = MOEPCB_OTA_STATE_IDLE;
    out->board_id = MOEPCB_THIS_BOARD_ID;
}

uint8_t MoEPCB_BootMetaLoad(const moepcb_flash_ops_t *ops, moepcb_boot_meta_t *out)
{
    moepcb_boot_meta_t rec;

    if ((ops == NULL) || (out == NULL))
    {
        return 0U;
    }
    if (ops->read(MOEPCB_BOOT_META_ADDR, (uint8_t *)&rec, (uint32_t)sizeof(rec)) != 0)
    {
        MoEPCB_BootMetaDefaults(out);
        return 0U;
    }
    if ((rec.magic != MOEPCB_BOOT_META_MAGIC) ||
        (rec.version != MOEPCB_BOOT_META_VERSION) ||
        (rec.size != (uint16_t)sizeof(moepcb_boot_meta_t)) ||
        (rec.meta_crc32 != meta_compute_crc(&rec)))
    {
        MoEPCB_BootMetaDefaults(out);
        return 0U;
    }
    *out = rec;
    return 1U;
}

uint8_t MoEPCB_BootMetaSave(const moepcb_flash_ops_t *ops, const moepcb_boot_meta_t *meta)
{
    moepcb_boot_meta_t rec;
    const uint32_t *words;
    uint32_t count;
    uint32_t i;

    if ((ops == NULL) || (meta == NULL))
    {
        return 0U;
    }
    rec = *meta;
    rec.magic      = MOEPCB_BOOT_META_MAGIC;
    rec.version    = MOEPCB_BOOT_META_VERSION;
    rec.size       = (uint16_t)sizeof(moepcb_boot_meta_t);
    rec.meta_crc32 = meta_compute_crc(&rec);

    if (ops->erase_page(MOEPCB_BOOT_META_ADDR) != 0)
    {
        return 0U;
    }

    words = (const uint32_t *)&rec;
    count = (uint32_t)(sizeof(rec) / 4U);
    for (i = 0U; i < count; ++i)
    {
        if (ops->program_word(MOEPCB_BOOT_META_ADDR + (i * 4U), words[i]) != 0)
        {
            return 0U;
        }
    }

    /* Read back and verify. */
    {
        moepcb_boot_meta_t check;
        if (!MoEPCB_BootMetaLoad(ops, &check))
        {
            return 0U;
        }
        if (check.meta_crc32 != rec.meta_crc32)
        {
            return 0U;
        }
    }
    return 1U;
}

/* ---- Boot Decision & Slot B -> Slot A Swap ------------------------------- */

static uint8_t word_looks_like_code(uint32_t word)
{
    return (word != 0xFFFFFFFFU) && (word != 0x00000000U);
}

uint8_t MoEPCB_BootSlotAValid(const moepcb_flash_ops_t *ops)
{
    uint32_t first_word = 0xFFFFFFFFU;
    if ((ops == NULL) ||
        (ops->read(MOEPCB_SLOT_A_ADDR, (uint8_t *)&first_word, 4U) != 0))
    {
        return 0U;
    }
    return word_looks_like_code(first_word);
}

static int copy_slot_b_to_a(const moepcb_flash_ops_t *ops,
                            uint32_t image_size,
                            void (*progress_cb)(uint32_t done_pages, uint32_t total_pages))
{
    uint32_t total_pages = (image_size + MOEPCB_FLASH_PAGE_SIZE - 1U) / MOEPCB_FLASH_PAGE_SIZE;
    uint32_t page;
    uint32_t chunk_words[64]; /* 256 bytes stack buffer */

    for (page = 0U; page < total_pages; ++page)
    {
        uint32_t page_off = page * MOEPCB_FLASH_PAGE_SIZE;
        uint32_t dst_page = MOEPCB_SLOT_A_ADDR + page_off;
        uint32_t src_page = MOEPCB_SLOT_B_ADDR + page_off;
        uint32_t page_bytes = image_size - page_off;
        uint32_t off;

        if (page_bytes > MOEPCB_FLASH_PAGE_SIZE)
        {
            page_bytes = MOEPCB_FLASH_PAGE_SIZE;
        }

        if (ops->erase_page(dst_page) != 0)
        {
            return -1;
        }
        BOOT_IWDG_RELOAD();

        off = 0U;
        while (off < page_bytes)
        {
            uint32_t n = page_bytes - off;
            uint32_t wcount;
            uint32_t w;

            BOOT_IWDG_RELOAD();

            if (n > (uint32_t)sizeof(chunk_words))
            {
                n = (uint32_t)sizeof(chunk_words);
            }
            /* Pad tail of last non-word-aligned chunk with 0xFF. */
            if ((n & 3U) != 0U)
            {
                uint8_t *b = (uint8_t *)chunk_words;
                uint32_t pad_end = (n + 3U) & ~3U;
                uint32_t k;
                for (k = n; k < pad_end; ++k)
                {
                    b[k] = 0xFFU;
                }
            }
            if (ops->read(src_page + off, (uint8_t *)chunk_words, n) != 0)
            {
                return -1;
            }
            wcount = (n + 3U) / 4U;
            if ((ops->program_page_fast != NULL) && (((dst_page + off) & 0xFFU) == 0U))
            {
                if (wcount < 64U)
                {
                    uint32_t k;
                    for (k = wcount; k < 64U; ++k)
                    {
                        chunk_words[k] = 0xFFFFFFFFU;
                    }
                }
                if (ops->program_page_fast(dst_page + off, chunk_words) != 0)
                {
                    return -1;
                }
            }
            else
            {
                for (w = 0U; w < wcount; ++w)
                {
                    if (ops->program_word(dst_page + off + (w * 4U), chunk_words[w]) != 0)
                    {
                        return -1;
                    }
                }
            }
            off += n;
        }

        if (progress_cb != NULL)
        {
            progress_cb(page + 1U, total_pages);
        }
    }

    return 0;
}

moepcb_boot_decision_t MoEPCB_BootDecide(
    const moepcb_flash_ops_t *ops,
    uint8_t force_dfu,
    uint8_t board_id,
    void (*progress_cb)(uint32_t done_pages, uint32_t total_pages))
{
    moepcb_boot_meta_t meta;

    if (ops == NULL)
    {
        return MOEPCB_BOOT_ENTER_DFU;
    }

    if (force_dfu != 0U)
    {
        return MOEPCB_BOOT_ENTER_DFU;
    }

    if (MoEPCB_BootMetaLoad(ops, &meta) &&
        (meta.state == MOEPCB_OTA_STATE_PENDING))
    {
        uint32_t first_word = 0xFFFFFFFFU;
        uint8_t slot_b_ok = 0U;

        if ((meta.board_id == board_id) &&
            (meta.image_size > 0U) &&
            (meta.image_size <= MOEPCB_SLOT_A_SIZE) &&
            (ops->read(MOEPCB_SLOT_B_ADDR, (uint8_t *)&first_word, 4U) == 0) &&
            word_looks_like_code(first_word))
        {
            uint32_t b_crc = MoEPCB_Crc32Flash(ops, MOEPCB_SLOT_B_ADDR, meta.image_size);
            if (b_crc == meta.image_crc32)
            {
                slot_b_ok = 1U;
            }
        }

        if (slot_b_ok)
        {
            if ((copy_slot_b_to_a(ops, meta.image_size, progress_cb) == 0) &&
                (MoEPCB_Crc32Flash(ops, MOEPCB_SLOT_A_ADDR, meta.image_size) == meta.image_crc32))
            {
                meta.state = MOEPCB_OTA_STATE_CONFIRMED;
                meta.sequence += 1U;
                (void)MoEPCB_BootMetaSave(ops, &meta);
                return MOEPCB_BOOT_REBOOT_TO_APP;
            }
            /* Copy failed (flash error or verify mismatch): leave PENDING intact
             * so a subsequent power cycle can retry from untouched Slot B, unless
             * Slot A is now invalid in which case stay in DFU for USB recovery. */
            if (!MoEPCB_BootSlotAValid(ops))
            {
                return MOEPCB_BOOT_ENTER_DFU;
            }
        }
        else
        {
            /* Slot B image was corrupt or wrong board: do NOT touch Slot A. */
            meta.state = MOEPCB_OTA_STATE_FAILED;
            (void)MoEPCB_BootMetaSave(ops, &meta);
        }
    }

    if (MoEPCB_BootSlotAValid(ops))
    {
        return MOEPCB_BOOT_JUMP_APP;
    }

    return MOEPCB_BOOT_ENTER_DFU;
}
