#ifndef CIRNO_CONFIG_STORE_H
#define CIRNO_CONFIG_STORE_H

#include <stdint.h>

/* Power-off memory: the one place the panel's settings survive a power cycle.
 *
 * Why flash and not "just keep it in RAM"
 * ---------------------------------------
 * The board has no battery-backed domain and no external EEPROM, so "remember
 * this next time" means writing the same flash the firmware runs from. There is
 * also no separate data-flash window to write instead: CH32V208WBU6 reports
 * 128 KiB of zero-wait code flash, and the images here (189 KB) are larger than
 * that, so everything lives in one 480 KiB array. This module therefore claims
 * one page at the top of the application region and treats it as a record.
 *
 * The one thing that follows from that, and that callers must respect: a page
 * erase blocks the flash bus, and this firmware is a CMSIS-DAP probe. See
 * Config_Store_Save() for the ~7 ms stall and what it costs.
 *
 * Where the page is
 * -----------------
 * CIRNO_CONFIG_FLASH_ADDR is the last 4 KiB page of the 256 KiB application
 * region the BLE linker script declares (Link_ble.ld), which leaves ~65 KiB of
 * headroom above the current 191 KB image. CH32V20x erases in 4 KiB pages
 * (FLASH_ErasePage in the vendor driver, and FLASH_PAGE_SIZE 4096 in the
 * vendor's own flash example), so the base is page-aligned by construction.
 *
 * IT IS AN 0x0800_0000 ADDRESS, NOT AN 0x0000_0000 ONE, and that is the whole
 * subtlety of this file. The chip runs from 0x00000000 (Link_ble.ld's FLASH
 * ORIGIN), but the flash programming controller takes addresses in the alias
 * window at 0x08000000 -- ch32v20x.h spells it out next to the constant:
 *
 *     #define FLASH_BASE  ((uint32_t)0x08000000)  \
 *         // (comment, verbatim) FLASH base address in the alias region
 *
 * and every vendor routine that writes flash uses that window:
 * FLASH_Program/main.c erases 0x08008000 and 0x08020000, and the IAP example
 * stores its calibration word at 0x08038000-4. Writing 0x0003F000 into
 * FLASH->ADDR instead does not fault -- the status codes come back looking
 * successful -- but nothing is programmed, and the next read returns whatever
 * was there. That is exactly how this module first shipped: the record never
 * persisted, and the only symptom was "power-off memory does not work".
 *
 * Two constraints hold that address in place:
 *   - it must stay above the image. `make check-config-page` (firmware/Makefile)
 *     fails the build if the linked image ever grows into it, rather than
 *     letting a firmware update silently overwrite the user's settings. The
 *     check compares the ELF's load addresses, which live in the 0x0000_0000
 *     window, so it converts to the alias before comparing.
 *   - it must not collide with the BLE stack's NV store. That one is opt-in by
 *     SNVAddr, and MoEPCB_BleWchRuntimeInit() leaves it zero (bonding data is
 *     not persisted), so nothing else writes this region today. If bonding is
 *     ever turned on, SNVAddr must be given its own page and CIRNO_CONFIG_*
 *     moved -- otherwise the two would erase each other's data.
 *
 * What is stored, and what "off" means
 * ------------------------------------
 * Every field is a plain value, not a delta, and the record carries a magic, a
 * version and a CRC. A blank chip (all 0xFF), a torn write, or a record written
 * by a firmware whose layout differed all fail the check and are reported as
 * "nothing remembered" -- the board then boots on its compile-time defaults,
 * which is the only safe answer when the alternative is trusting garbage.
 *
 * `remember_enabled` is the menu switch that gates the rest. When it is clear,
 * the other fields are still stored faithfully but must not be applied at boot;
 * clearing it is not the same as erasing the record, so flipping the switch off
 * and back on returns the settings the user had, which is what a person
 * expects from a toggle. */

/* Gate for the whole feature. Settable at build time so an image can ship
 * without flash writes at all (-DCIRNO_CONFIG_STORE=0), which is what the
 * lights-only images do: they have no panel-key menu to drive it. */
#ifndef CIRNO_CONFIG_STORE
#define CIRNO_CONFIG_STORE 1
#endif

#ifndef CIRNO_CONFIG_FLASH_ADDR
/* The alias-window address of the page. See "Where the page is" above for why
 * this is 0x0803F000 and not 0x0003F000 -- the latter is where the same byte
 * lives when executed from, but the programming controller will not accept it. */
#define CIRNO_CONFIG_FLASH_ADDR 0x0803F000U
#endif
#ifndef CIRNO_CONFIG_FLASH_PAGE
#define CIRNO_CONFIG_FLASH_PAGE 0x1000U
#endif

/* The stored settings, as a flat record. Fixed-width fields and no padding
 * surprises: the CRC is computed over sizeof(cirno_config_t), so a compiler
 * that inserted a gap between two members would make records written by one
 * build unreadable by another. Every field is uint8_t/uint32_t and the struct
 * is asserted to be gap-free in the .c. */
typedef struct
{
    uint32_t magic;         /* CIRNO_CONFIG_MAGIC when valid                   */
    uint16_t version;       /* CIRNO_CONFIG_VERSION                            */
    uint16_t size;          /* sizeof(cirno_config_t)                          */
    uint32_t crc;           /* CRC-32 over the record with this field zeroed   */

    uint8_t  remember_enabled; /* 0 = boot on defaults, 1 = apply below        */
    uint8_t  pattern;          /* LED_Animation_SetPattern() value             */
    uint8_t  brightness;       /* LED_Animation_SetBrightness() value 0..3     */
    uint8_t  ble_advertising;  /* radio advertising on at boot                 */
    uint8_t  usb_personality;  /* USB_Personality_* value at boot              */
    uint8_t  touch_locked;     /* pads muted at boot                           */

    uint32_t reserved;         /* keeps the record 24 bytes; zeroed on write   */
} cirno_config_t;

/* Read the record out of flash. Returns 1 and fills *out when a valid record is
 * present, 0 otherwise (blank chip, bad magic, version or size mismatch, or a
 * failed CRC). Never writes. Safe to call before the main loop starts.
 *
 * *out is always zeroed on failure, so a caller that ignores the return value
 * cannot act on what happened to be in the buffer. */
uint8_t Config_Store_Load(cirno_config_t *out);

/* Write the record. Returns 1 on success, 0 if the page erase or the program
 * step reported a failure.
 *
 * This is the only blocking call in the module and it deliberately blocks:
 * erasing a CH32V20x page takes on the order of a few milliseconds during which
 * flash is not readable, so no code (interrupt vector, USB endpoint buffer,
 * BLE stack) can run from it. The caller must be a main-loop context that has
 * accepted a USB hiccup -- the panel-key menu is the only one, and it runs
 * outside any transfer. Do not call it from an interrupt.
 *
 * The page is erased and rewritten in full on every save. There is no
 * read-modify-write and no A/B pair: the record fits in one page with room to
 * spare, saves happen only when a human presses a button, and a torn write is
 * already handled by the CRC at load time (the board falls back to defaults
 * rather than applying half a record).
 *
 * The CRC is computed with the crc field zeroed, and the field is written last
 * so that a reset between the two steps leaves the "not yet valid" value in
 * place. */
uint8_t Config_Store_Save(const cirno_config_t *config);

/* Fill *out with the values a blank board boots on. Does not touch flash. */
void Config_Store_Defaults(cirno_config_t *out);

/* Raw bytes of the record as they sit in flash, for the vendor diagnostic
 * command (DAP_vendor.c subcommand 0x17). Returns how many bytes were copied.
 *
 * This exists because "the settings do not stick" has several very different
 * causes -- the page was never programmed, it was programmed and then the read
 * path rejects it, or a different address is being read than written -- and
 * they are indistinguishable from outside the chip by pressing buttons. Reading
 * the page directly separates them in one round trip.
 *
 * Deliberately bypasses the validity checks: this is the raw page, so a caller
 * can see a bad magic or a torn write rather than being told "no record". */
uint32_t Config_Store_RawRead(uint8_t *out, uint32_t max);

/* Force a write of the current in-RAM record, bypassing the "already identical"
 * shortcut, and report what the flash driver said. For the diagnostic command:
 * it is the only way to tell a silently-failing erase from a save that was never
 * called in the first place. Returns the FLASH_Status of the erase step (0 =
 * FLASH_COMPLETE) plus the program step in *program_status. */
int32_t Config_Store_ForceWrite(uint32_t *program_status);

/* FLASH->STATR and FLASH->CTLR as they read right now, plus the same two values
 * sampled after a single FLASH_WaitForLastOperation() call. For the diagnostic
 * command: "the driver returns TIMEOUT" has two very different causes -- the
 * busy flag is genuinely stuck, or the wait's own bookkeeping is wrong -- and
 * the registers say which. */
void Config_Store_FlashRegs(uint32_t *status_ctl_before,
                            uint32_t *status_ctl_after);

/* Counters for the diagnostic channel: how many times Save() was entered, how
 * many times it actually erased+programmed (i.e. got past the "identical, skip"
 * test), and how many of those returned success. "Settings do not stick" cannot
 * be told apart from "Save() is never called" without these. */
void Config_Store_Counters(uint32_t *entered, uint32_t *written,
                           uint32_t *succeeded, uint32_t *last_status);

#endif
