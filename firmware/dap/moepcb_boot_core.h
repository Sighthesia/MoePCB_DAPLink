#ifndef MOEPCB_BOOT_CORE_H
#define MOEPCB_BOOT_CORE_H

#include <stdint.h>
#include "moepcb_boot_meta.h"

/* Result codes for MoEPCB_BootDecide(). */
typedef enum {
    MOEPCB_BOOT_JUMP_APP       = 0, /* Slot A valid, no DFU request -> jump to Slot A */
    MOEPCB_BOOT_ENTER_DFU      = 1, /* Stay in USB HID bootloader recovery mode */
    MOEPCB_BOOT_REBOOT_TO_APP  = 2, /* Swap B -> A succeeded -> NVIC_SystemReset() */
} moepcb_boot_decision_t;

/* Load and validate moepcb_boot_meta_t from MOEPCB_BOOT_META_ADDR.
 * Returns 1 if valid, 0 if blank/corrupt (and fills *out with defaults). */
uint8_t MoEPCB_BootMetaLoad(const moepcb_flash_ops_t *ops, moepcb_boot_meta_t *out);

/* Save moepcb_boot_meta_t to MOEPCB_BOOT_META_ADDR (computes meta_crc32).
 * Returns 1 on success, 0 on flash error / verify mismatch. */
uint8_t MoEPCB_BootMetaSave(const moepcb_flash_ops_t *ops, const moepcb_boot_meta_t *meta);

/* Fill *out with a clean IDLE metadata struct. */
void MoEPCB_BootMetaDefaults(moepcb_boot_meta_t *out);

/* Quick sanity check that Slot A's first word looks like a valid RISC-V entry
 * (neither erased 0xFFFFFFFF nor zeroed 0x00000000). */
uint8_t MoEPCB_BootSlotAValid(const moepcb_flash_ops_t *ops);

/* Run the bootloader decision & pending-update swap state machine.
 * - force_dfu: non-zero if RAM mailbox requested USB DFU recovery.
 * - board_id:  expected board ID (MOEPCB_THIS_BOARD_ID).
 * - progress_cb: optional callback invoked as pages are copied (done, total). */
moepcb_boot_decision_t MoEPCB_BootDecide(
    const moepcb_flash_ops_t *ops,
    uint8_t force_dfu,
    uint8_t board_id,
    void (*progress_cb)(uint32_t done_pages, uint32_t total_pages));

#endif /* MOEPCB_BOOT_CORE_H */
