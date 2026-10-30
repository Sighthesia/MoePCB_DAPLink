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
 * region the BLE linker script declares (Link_ble.ld), which leaves ~66 KiB of
 * headroom above the current 189 KB image. CH32V20x erases in 4 KiB pages
 * (FLASH_Page_Erase in the vendor driver, and FLASH_PAGE_SIZE 4096 in the
 * vendor's own flash example), so the base is page-aligned by construction.
 *
 * Two constraints hold that address in place:
 *   - it must stay above the image. `make check-config-page` (firmware/Makefile)
 *     fails the build if the linked image ever grows into it, rather than
 *     letting a firmware update silently overwrite the user's settings.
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
#define CIRNO_CONFIG_FLASH_ADDR 0x0003F000U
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

#endif
