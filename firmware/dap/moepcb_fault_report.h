/* moepcb_fault_report.h - crash/hang forensics for the BLE runtime image
 *
 * Why this exists
 * ---------------
 * The BLE Peripheral bring-up has twice been observed to stop the board dead:
 * the USB device is still attached (D+ pullup up, `USBFS_Device_Init()` ran)
 * but the host never finishes enumeration, no advertising appears and the
 * WS2812 strip never emits its first frame. That signature only says "the CPU
 * never came back out of the first main-loop iteration"; it cannot say whether
 * the core hard-faulted, or sat in an endless loop with interrupts off, and it
 * cannot say where.
 *
 * The board has no spare debug channel (SWD is used to probe *other* targets),
 * so the image reports on itself: the fault handler latches the exception CSRs
 * into a reset-surviving RAM record and reboots, and an independent watchdog
 * covers the "endless loop" case. The boot after the failure notices the
 * record, skips the BLE bring-up entirely and just serves the record over
 * CMSIS-DAP vendor command 0x80/0x13, so the report can be read repeatedly
 * without the target having to survive the path that killed it.
 *
 *   python3 firmware/tools/ble_diag_read.py --fault
 *
 * See also firmware/tools/BLE_DIAG.md (stage codes and command layout) and
 * firmware/dap/moepcb_ble_wch_runtime.c (the stages this record annotates).
 */
#ifndef MOEPCB_FAULT_REPORT_H
#define MOEPCB_FAULT_REPORT_H

#include <stdint.h>

/* Payload returned by vendor sub-command 0x13 (see DAP_vendor.c). */
#define MOEPCB_FAULT_PAYLOAD_LEN 40U

/* record.kind */
#define MOEPCB_FAULT_KIND_NONE      0U /* nothing latched                     */
#define MOEPCB_FAULT_KIND_HARDFAULT 1U /* HardFault_Handler latched the CSRs  */
#define MOEPCB_FAULT_KIND_WATCHDOG  2U /* IWDG fired: main loop stopped       */
#define MOEPCB_FAULT_KIND_NMI       3U /* NMI_Handler latched the CSRs        */

/* record.watchdog: 0 = not armed this boot, 1 = armed (feed expected) */
#define MOEPCB_FAULT_WD_DISARMED 0U
#define MOEPCB_FAULT_WD_ARMED    1U

/*
 * Decide this boot's path and arm the record.
 *
 * Return: 1 = a previous boot died and left a readable record, so this boot
 *             must NOT run the BLE bring-up (report mode);
 *         0 = normal boot.
 *
 * Must be the first thing main() calls: it reads and clears the RCC reset
 * flags, and a report written by a different image (different build
 * fingerprint) is discarded rather than presented as if it were ours.
 */
int MoEPCB_FaultReportInit(void);

/* Note how far the BLE bring-up got. Called by the BLE stage recorder, which
 * is why it lives in the record instead of in a BSS global: BSS is zeroed on
 * every boot, and the stage of interest belongs to the boot that died. */
void MoEPCB_FaultReportNoteStage(uint8_t stage);

/* One main-loop iteration completed. Cheap volatile increment. */
void MoEPCB_FaultReportHeartbeat(void);

/*
 * Independent watchdog (IWDG, clocked from the LSI) with a timeout far longer
 * than any legitimate loop iteration, so it only fires when the main loop
 * stops. Armed before the BLE bring-up, fed once per iteration. If it fires,
 * the next boot finds RCC_FLAG_IWDGRST and reports kind = WATCHDOG.
 */
void MoEPCB_FaultReportArmWatchdog(void);
void MoEPCB_FaultReportFeedWatchdog(void);

/* Copy MOEPCB_FAULT_PAYLOAD_LEN bytes of the record into `out`; returns the
 * number of bytes written (0 when the image has no record support). */
uint32_t MoEPCB_FaultReportSnapshot(uint8_t *out);

/* Host asked to clear the record (vendor sub-command 0x14): the next
 * main-loop pass reboots into the normal path. RequestClear only sets the
 * request; the reboot has to wait until the response has gone out. */
void MoEPCB_FaultReportRequestClear(void);

/* Returns 1 (and drops the record) when a clear was requested. The caller must
 * then reboot: the record is only gone once this has been consumed, so the next
 * boot comes up on the normal BLE path instead of back in report mode. */
int MoEPCB_FaultReportClearPending(void);

#endif /* MOEPCB_FAULT_REPORT_H */
