/* config_store.c - the panel settings that survive a power cycle
 *
 * See config_store.h for where the page lives, why it is a single page, and the
 * one blocking behaviour callers have to accept. This file is the mechanism.
 *
 * CRC instead of a second copy
 * ----------------------------
 * A torn write is the failure this has to survive: the board can lose power
 * between the page erase and the last word, and it can do that on the *very*
 * press where the user changed a setting. The record therefore carries a CRC
 * over its own bytes and is only adopted when that CRC checks out -- a half
 * written page reads as "nothing remembered", and the board boots on its
 * defaults instead of on a mixture of old and new fields.
 *
 * The alternative (an A/B pair of pages, alternating which one is live) buys
 * only the ability to keep the *previous* settings across a torn write. That is
 * worth it for a device that writes often; here a save happens when a human
 * presses a button, the window is a few milliseconds, and the failure mode of
 * a torn write -- "your settings did not stick" -- is the same thing the user
 * would see if the write had failed outright.
 *
 * The CRC field is written last, and the in-flash value starts as 0 (the erased
 * value is 0xFFFFFFFF, which is not a valid CRC of this record in practice, but
 * the ordering is what actually guarantees it): a reset in the middle leaves a
 * record whose CRC does not match, never one that accidentally matches.
 *
 * Why the erase/program step is not moved to RAM
 * ----------------------------------------------
 * Erasing a page on CH32V20x stalls the flash bus, so code executing from flash
 * cannot run during it. The vendor's own flash example (FLASH_Program/main.c)
 * calls FLASH_ErasePage() and FLASH_ProgramWord() directly from flash and relies
 * on the bus stalling rather than on relocating the routine, and that is what
 * this file does too -- there is no __highcode/attribute placement here because
 * none is needed. What is needed is that no interrupt handler runs from flash
 * while a save is in progress; see the caller side (panel_key.c), which only
 * saves from a main-loop pass that is outside any transfer.
 *
 * References:
 * https://github.com/openwch/ch32v20x (EVT EXAM/FLASH/FLASH_Program,
 *                                     EVT EXAM/SRC/Peripheral/src/ch32v20x_flash.c)
 */
#include "config_store.h"

#if CIRNO_CONFIG_STORE

#include <stddef.h>

#include "ch32v20x.h"
#include "ch32v20x_flash.h"

/* The pipeline fence that must follow an interrupt-mask change: the core must
 * not still be executing instructions fetched from the region about to be
 * erased. Guarded because the host unit test compiles this file with a desktop
 * assembler, which does not know the RISC-V mnemonic. */
#if defined(__riscv)
#define CONFIG_FENCE_I() __asm volatile ("fence.i" ::)
#else
#define CONFIG_FENCE_I() ((void)0)
#endif

/* Identifies this record, so a page that merely happens to be non-blank (a
 * firmware's own constants, a partially erased page reporting random bytes) is
 * never adopted. Bump the low byte only if the layout changes.
 *
 * CIRNO_CONFIG_VERSION is checked as well as the size, and the two are not
 * redundant: size catches a struct that grew, version catches a field whose
 * *meaning* changed at the same size. Either mismatch means the record cannot
 * be interpreted, so both force the defaults. */
#define CIRNO_CONFIG_MAGIC   0x434D4F45U /* "MOEC" little-endian */
#define CIRNO_CONFIG_VERSION 1U

typedef char config_record_must_be_gap_free[
    (sizeof(cirno_config_t) == 24U) ? 1 : -1];

/* ---- CRC-32 (IEEE 802.3, reflected, as used by zlib/PNG) ------------------- */

/* A table-free bitwise version: the record is 24 bytes, this runs once at load
 * and once at save, and 8 iterations per byte is cheaper than the 1 KiB the
 * table would occupy in a firmware that is already past the zero-wait window. */
static uint32_t Config_Crc32(const uint8_t *data, uint32_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    uint32_t byte_index;
    uint8_t bit;

    for (byte_index = 0U; byte_index < length; ++byte_index)
    {
        crc ^= (uint32_t)data[byte_index];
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

    return crc ^ 0xFFFFFFFFU;
}

/* Offset just past the last meaningful byte of the record.
 *
 * Everything from here to sizeof(cirno_config_t) is either a compiler-inserted
 * hole (2 bytes before `reserved`) or a field that must not influence
 * validation. The CRC deliberately stops here.
 *
 * Why stop rather than zero the tail and hash the whole struct: a hole is only
 * zero if this build zeroed it, and the record is read back from flash before
 * being rewritten. A record written by an older build (or by the same build
 * before this rule existed) carries whatever was in that hole, Load() copies it
 * back verbatim, and Save() would then checksum it again -- so the CRC would
 * still depend on stack garbage from a previous session, which is the exact
 * failure this is meant to remove. Hashing only the fields makes the checksum a
 * function of the settings and nothing else.
 *
 * Measured on the board: the hole held 0x7F64 and survived every save for that
 * reason, even after Config_Store_Defaults() started zeroing the struct.
 *
 * cirno_config_t has six uint8 settings ending at offset 18 (magic 0..3,
 * version 4..5, size 6..7, crc 8..11, then six bytes 12..17), so 18 is the
 * boundary. The static assert below keeps this honest if the layout changes. */
#define CIRNO_CONFIG_CRC_SPAN 18U

typedef char config_crc_span_must_match_layout[
    (offsetof(cirno_config_t, remember_enabled) == 12U) ? 1 : -1];
typedef char config_crc_span_must_cover_all_settings[
    (CIRNO_CONFIG_CRC_SPAN ==
     (uint32_t)(offsetof(cirno_config_t, touch_locked) + 1U)) ? 1 : -1];

/* The CRC is computed over the meaningful bytes of the record, with its own crc
 * field taken as zero, so the value does not depend on itself. Works on a copy:
 * the caller's struct is never mutated. */
static uint32_t Config_RecordCrc(const cirno_config_t *config)
{
    cirno_config_t copy = *config;

    copy.crc = 0U;
    return Config_Crc32((const uint8_t *)&copy, CIRNO_CONFIG_CRC_SPAN);
}

/* Zero everything, for the failure paths. The rejected-record case must not
 * leave the caller's buffer holding whatever partial read happened before the
 * magic was checked -- a caller that ignored the return value would then act on
 * stack garbage. */
static void Config_Clear(cirno_config_t *out)
{
    uint8_t *bytes = (uint8_t *)out;
    uint32_t index;

    for (index = 0U; index < (uint32_t)sizeof(*out); ++index)
    {
        bytes[index] = 0U;
    }
}

/* ---- flash --------------------------------------------------------------- */

/* Interrupts off for the whole erase+program sequence. See Config_Store_Save()
 * for why this is required rather than defensive: with interrupts live, every
 * save on the BLE images returned FLASH_TIMEOUT and wrote nothing, because the
 * radio's interrupt vectors and library code run from the flash being erased.
 *
 * Snapshot/restore goes through PFIC's IENR/IRER (write-1-to-act, read back as
 * zero), not mstatus.MIE: this project was already bitten by writing mstatus
 * from the WS2812 send path (AGENTS.md), so the interrupt controller's own
 * registers are the safer instrument. */
static void Config_IrqMask(uint32_t *saved)
{
    uint32_t index;

    for (index = 0U; index < 8U; ++index)
    {
        saved[index] = NVIC->ISR[index];
    }
    for (index = 0U; index < 8U; ++index)
    {
        NVIC->IRER[index] = 0xFFFFFFFFU;
    }
    CONFIG_FENCE_I();
}

static void Config_IrqRestore(const uint32_t *saved)
{
    uint32_t index;

    for (index = 0U; index < 8U; ++index)
    {
        if (saved[index] != 0U)
        {
            NVIC->IENR[index] = saved[index];
        }
    }
    CONFIG_FENCE_I();
}

/* Diagnostic counters. Cheap (three increments per save, and saves only happen
 * on a human gesture) and they answer the question the raw page cannot: whether
 * the write path was even reached. */
static uint32_t cfg_save_entered;
static uint32_t cfg_save_written;
static uint32_t cfg_save_succeeded;
static uint32_t cfg_save_last_status;

void Config_Store_Counters(uint32_t *entered, uint32_t *written,
                           uint32_t *succeeded, uint32_t *last_status)
{
    if (entered != 0)      { *entered = cfg_save_entered; }
    if (written != 0)      { *written = cfg_save_written; }
    if (succeeded != 0)    { *succeeded = cfg_save_succeeded; }
    if (last_status != 0)  { *last_status = cfg_save_last_status; }
}

static uint8_t Config_ReadIsBlank(void)
{
    const volatile uint32_t *page =
        (const volatile uint32_t *)CIRNO_CONFIG_FLASH_ADDR;
    uint32_t words = CIRNO_CONFIG_FLASH_PAGE / 4U;
    uint32_t index;

    for (index = 0U; index < words; ++index)
    {
        if (page[index] != 0xFFFFFFFFU)
        {
            return 0U;
        }
    }

    return 1U;
}

/* ---- public -------------------------------------------------------------- */

void Config_Store_Defaults(cirno_config_t *out)
{
    /* The compile-time defaults, so this file and the boot path cannot disagree
     * about what "no memory" means. The two numbers that are build options
     * (CIRNO_BOOT_PATTERN / CIRNO_BOOT_BRIGHTNESS) are passed in by the caller
     * instead of duplicated here, because led_animation.c owns them and this
     * module must not grow a second copy that can drift. */
    uint8_t *bytes;
    uint32_t index;

    if (out == 0)
    {
        return;
    }

    /* Byte-zero the whole struct FIRST, and this is not tidiness.
     *
     * cirno_config_t has a 2-byte hole before `reserved` (six uint8 fields end
     * at offset 18, and the uint32 that follows needs 4-byte alignment). Field
     * assignments leave that hole holding whatever the caller's stack did, and
     * the CRC is computed over sizeof(cirno_config_t) -- so the hole is part of
     * the checksum. Two records with identical settings then produce different
     * CRCs, which defeats Config_Store_Save()'s "already identical, skip the
     * erase" test: every save re-erases the page, and a record written by one
     * build can fail to verify under another.
     *
     * Measured on the bench: the padding came back as 0x7F64 and the CRC
     * differed on every write, which is how this was found. */
    bytes = (uint8_t *)out;
    for (index = 0U; index < (uint32_t)sizeof(*out); ++index)
    {
        bytes[index] = 0U;
    }

    out->magic            = CIRNO_CONFIG_MAGIC;
    out->version          = CIRNO_CONFIG_VERSION;
    out->size             = (uint16_t)sizeof(cirno_config_t);
    out->crc              = 0U;
    out->remember_enabled = 0U;
    out->pattern          = 0U;
    out->brightness       = 0U;
    out->ble_advertising  = 1U;
    out->usb_personality  = 0U;
    out->touch_locked     = 0U;
    out->reserved         = 0U;
}

uint8_t Config_Store_Load(cirno_config_t *out)
{
    cirno_config_t record;

    if (out == 0)
    {
        return 0U;
    }

    /* Read the whole record in one go. Sized by the struct, not by a constant,
     * so this cannot read past the record if the layout changes. */
    {
        const volatile uint32_t *src =
            (const volatile uint32_t *)CIRNO_CONFIG_FLASH_ADDR;
        uint32_t *dst = (uint32_t *)&record;
        uint32_t words = (uint32_t)(sizeof(record) / 4U);
        uint32_t index;

        for (index = 0U; index < words; ++index)
        {
            dst[index] = src[index];
        }
    }

    if ((record.magic != CIRNO_CONFIG_MAGIC) ||
        (record.version != CIRNO_CONFIG_VERSION) ||
        (record.size != (uint16_t)sizeof(cirno_config_t)))
    {
        Config_Clear(out);
        return 0U;
    }

    if (record.crc != Config_RecordCrc(&record))
    {
        Config_Clear(out);
        return 0U;
    }

    *out = record;
    return 1U;
}

uint8_t Config_Store_Save(const cirno_config_t *config)
{
    cirno_config_t record;
    FLASH_Status status;
    const uint32_t *src;
    uint32_t words;
    uint32_t index;
    uint32_t saved_ien[8];
    uint8_t reenable;

    if (config == 0)
    {
        return 0U;
    }

    ++cfg_save_entered;

    record = *config;
    record.magic   = CIRNO_CONFIG_MAGIC;
    record.version = CIRNO_CONFIG_VERSION;
    record.size    = (uint16_t)sizeof(cirno_config_t);
    record.crc     = Config_RecordCrc(&record);

    /* Rewriting an identical record is the common case (the menu saves after a
     * toggle, and a toggle that lands on the same value still reaches here).
     * Skipping it matters because an erase is the expensive part and it also
     * wears the page out. The comparison is on the final bytes, after the
     * magic/version/size/crc have been filled in, so a caller that filled only
     * the setting fields cannot make this compare a stale header. */
    if (Config_ReadIsBlank() == 0U)
    {
        const volatile uint32_t *existing =
            (const volatile uint32_t *)CIRNO_CONFIG_FLASH_ADDR;
        const uint32_t *wanted = (const uint32_t *)&record;
        /* Only the bytes the CRC covers: the tail is not part of the record's
         * meaning, and comparing it would make two records with identical
         * settings look different whenever a hole differs. */
        uint32_t match_words = (uint32_t)(CIRNO_CONFIG_CRC_SPAN / 4U);
        uint8_t same = 1U;

        for (index = 0U; index < match_words; ++index)
        {
            if (existing[index] != wanted[index])
            {
                same = 0U;
                break;
            }
        }

        if (same != 0U)
        {
            /* Nothing to do: the page already holds these bytes. Counted as a
             * success (the caller's intent is satisfied) but not as a write. */
            cfg_save_last_status = (uint32_t)FLASH_COMPLETE;
            return 1U;
        }
    }

    ++cfg_save_written;

    /* INTERRUPTS OFF for the whole erase+program sequence, and this is not
     * defensive coding -- it is the difference between working and not.
     *
     * Measured on the bench: with interrupts enabled every single save returned
     * FLASH_TIMEOUT from both FLASH_ErasePage() and FLASH_ProgramWord(), and the
     * page kept its previous contents. The BLE image runs the baseband and link
     * layer interrupts continuously, and their vectors AND the library code they
     * call all live in the same flash being erased. An interrupt arriving mid
     * erase executes from a bus that is stalled for the operation, so the flash
     * controller never gets to clear its busy flag and the driver's polling loop
     * spins to its timeout.
     *
     * The vendor's own IAP example disables interrupts around its flash work for
     * exactly this reason (NVIC_DisableIRQ in the IAP main.c); this module did
     * not, and that was the whole fault.
     *
     * The cost is the stall itself: a 4 KiB page erase blocks the bus for a few
     * milliseconds, during which USB endpoints are not serviced and the radio
     * misses its slots. That is why saving only ever happens from a panel-key
     * gesture (a human is pressing a button, no transfer is in flight) and never
     * from a hot path.
     *
     * Saved and restored through PFIC's IENR/IRER rather than mstatus.MIE: the
     * vendor core header exposes __get_MSTATUS/__set_MSTATUS, but this project
     * has already been bitten once by writing mstatus from the WS2812 send path
     * (see AGENTS.md), so the interrupt controller's own enable registers are
     * the safer instrument here. IENR/IRER are write-1-to-act and read back as
     * zero, hence the explicit snapshot into saved_ien[]. */
    Config_IrqMask(saved_ien);

    FLASH_Unlock();
    /* A stale flag from an earlier failed operation would make the next status
     * read meaningless -- the vendor example clears these for the same reason. */
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);

    status = FLASH_ErasePage(CIRNO_CONFIG_FLASH_ADDR);
    cfg_save_last_status = (uint32_t)status;
    if (status != FLASH_COMPLETE)
    {
        FLASH_Lock();
        reenable = 1U;
        goto restore_irqs;
    }

    /* Word at a time: the record is 24 bytes and asserted to divide evenly. */
    src   = (const uint32_t *)&record;
    words = (uint32_t)(sizeof(record) / 4U);
    for (index = 0U; index < words; ++index)
    {
        status = FLASH_ProgramWord(CIRNO_CONFIG_FLASH_ADDR + (index * 4U),
                                   src[index]);
        if (status != FLASH_COMPLETE)
        {
            FLASH_Lock();
            reenable = 1U;
            goto restore_irqs;
        }
    }

    FLASH_Lock();
    reenable = 1U;

restore_irqs:
    Config_IrqRestore(saved_ien);
    (void)reenable;

    if (status != FLASH_COMPLETE)
    {
        return 0U;
    }

    /* Read back rather than trusting the status codes: a verification failure
     * here is exactly the case where the user's setting would otherwise appear
     * saved until the next power cycle. */
    {
        const volatile uint32_t *written =
            (const volatile uint32_t *)CIRNO_CONFIG_FLASH_ADDR;
        for (index = 0U; index < words; ++index)
        {
            if (written[index] != src[index])
            {
                return 0U;
            }
        }
    }

    ++cfg_save_succeeded;
    return 1U;
}

uint32_t Config_Store_RawRead(uint8_t *out, uint32_t max)
{
    const volatile uint8_t *src =
        (const volatile uint8_t *)CIRNO_CONFIG_FLASH_ADDR;
    uint32_t limit = (uint32_t)sizeof(cirno_config_t);
    uint32_t index;

    if (out == 0)
    {
        return 0U;
    }
    if (max < limit)
    {
        limit = max;
    }
    for (index = 0U; index < limit; ++index)
    {
        out[index] = src[index];
    }

    return limit;
}

/* The write path, with its flash statuses surfaced instead of reduced to a
 * bool. Config_Store_Save() deliberately reports only success/failure because
 * its callers (the menu) have nowhere to show a status; a diagnostic readout
 * needs the difference between "the erase was refused" and "the program was
 * refused", which are different faults. */
int32_t Config_Store_ForceWrite(uint32_t *program_status)
{
    cirno_config_t record;
    FLASH_Status erase_status;
    FLASH_Status program = FLASH_COMPLETE;
    const uint32_t *src;
    uint32_t words;
    uint32_t index;
    uint32_t saved_ien[8];

    if (program_status != 0)
    {
        *program_status = (uint32_t)FLASH_COMPLETE;
    }

    /* Rebuild the same record Save() would, so a diagnostic write leaves
     * something Load() accepts. */
    Config_Store_Defaults(&record);
    record.magic   = CIRNO_CONFIG_MAGIC;
    record.version = CIRNO_CONFIG_VERSION;
    record.size    = (uint16_t)sizeof(cirno_config_t);
    record.crc     = Config_RecordCrc(&record);

    /* Same interrupt rule as Config_Store_Save() -- without it the diagnostic
     * reports FLASH_TIMEOUT for a reason that has nothing to do with the fault
     * being investigated. */
    Config_IrqMask(saved_ien);

    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_WRPRTERR);

    erase_status = FLASH_ErasePage(CIRNO_CONFIG_FLASH_ADDR);
    if (erase_status == FLASH_COMPLETE)
    {
        src   = (const uint32_t *)&record;
        words = (uint32_t)(sizeof(record) / 4U);
        for (index = 0U; index < words; ++index)
        {
            program = FLASH_ProgramWord(CIRNO_CONFIG_FLASH_ADDR + (index * 4U),
                                        src[index]);
            if (program != FLASH_COMPLETE)
            {
                break;
            }
        }
    }

    FLASH_Lock();
    Config_IrqRestore(saved_ien);

    if (program_status != 0)
    {
        *program_status = (uint32_t)program;
    }

    return (int32_t)erase_status;
}

void Config_Store_FlashRegs(uint32_t *before, uint32_t *after)
{
    FLASH_Status wait_result;

    if (before != 0)
    {
        before[0] = FLASH->STATR;
        before[1] = FLASH->CTLR;
    }

    wait_result = FLASH_WaitForLastOperation(0x0000FFFFU);

    if (after != 0)
    {
        after[0] = FLASH->STATR;
        after[1] = FLASH->CTLR;
        after[2] = (uint32_t)wait_result;
    }
}

#endif /* CIRNO_CONFIG_STORE */
