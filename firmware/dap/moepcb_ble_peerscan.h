#ifndef MOEPCB_BLE_PEERSCAN_H
#define MOEPCB_BLE_PEERSCAN_H

#include <stdint.h>

/*
 * Peer scan (Central-role discovery) binding for the WCH V1.4 runtime.
 *
 * The runtime is a Peripheral: it advertises and serves NUS to one Central.
 * The planned interactive LED effect wants to know when a peer board is near,
 * so this module publishes the read side the effect will consume: how many
 * peer advertisements the radio received, plus the last one's address, RSSI
 * and payload bytes. It is the same co-existence question as "can one image
 * be connected *and* receive peer advertisements" - the answer decides whether
 * the effect can be driven by proximity at all.
 *
 * The scan runs through the *Central* role, not the Observer role. Measured on
 * hardware 2026-10-18 and matched against the shipped library binary:
 *
 *   - role.o holds a single `gapRole_TaskID` byte; GAPRole_ObserverEnable()
 *     returns bleInvalidRange (0x18) when it is already claimed, which is what
 *     happened with a Peripheral role in the image (the readout showed
 *     init_status 0x18 and the Peripheral's own start then failed with
 *     INVALIDPARAMETER 0x02, so the board stopped advertising entirely).
 *   - The Central role has its own slot (`gapCentralTaskID`) and
 *     GAPRole_RegisterCentralTaskID() promotes a Peripheral+Central image to
 *     master+slave (gapRole_MasterAndSlave = 1, gapRole_profileRole = 12 =
 *     CENTRAL|PERIPHERAL). GAP_DeviceInit() has a case for exactly that value,
 *     initializing the peripheral and central device managers together. This
 *     is the pairing the vendor EVT CentPeri example uses
 *     (vendor/ch32v20x/EVT/EXAM/BLE/CentPeri/APP/central.c has the scan half),
 *     so it is the supported way to scan next to advertising.
 *
 * Ordering is load-bearing and spans two calls; the *Peripheral-first* order is
 * the whole trick. What the shipped role.o/central.o actually do:
 *
 *   1. MoEPCB_BlePeerScanRoleInit() must run *after* GAPRole_PeripheralInit()
 *      and *before* GAPRole_PeripheralStartDevice(): GAPRole_CentralInit()
 *      runs the L2CAP/GAP/GATT/SM/GAPBondMgr/GATTServApp registrations only
 *      while `gapRole_TaskID` is still unclaimed (0 or 0xFF); once the
 *      Peripheral role owns it, CentralInit skips them (it only calls
 *      LL_MasterEnalbe then tails into GAPRole_CentralEnable), so nothing is
 *      registered twice. GAPRole_CentralEnable() then writes
 *      gapRole_profileRole = 8 and GAPRole_RegisterCentralTaskID() sees the
 *      slot already claimed, so it promotes the image to
 *      gapRole_MasterAndSlave = 1 and gapRole_profileRole = 12. Called in the
 *      other order, RegisterCentralTaskID() finds the slot free, skips that
 *      promotion, and the Peripheral would later overwrite profileRole with 7
 *      - the Central role would be configured but never actually initialized.
 *   2. GAPRole_PeripheralStartDevice() then hands profileRole 12 to
 *      GAP_DeviceInit(), whose role-12 case builds *both* device managers
 *      (GAP_ParamsInit(12), GAP_CentDevMgrInit + GAP_CentConnRegister +
 *      SM_InitiatorInit, falling through to GAP_PeriDevMgrInit +
 *      GAP_PeriConnRegister + SM_ResponderInit).
 *   3. MoEPCB_BlePeerScanStart() runs after the runtime has configured the
 *      Peripheral role and queued its start event; it registers this module's
 *      TMOS task and starts the Central role from a queued event.
 *   4. GAPRole_CentralStartDevice() then returns early (0) precisely because
 *      gapRole_MasterAndSlave is set - GAP_DeviceInit() was already run in
 *      dual mode by step 2. It only calls GAP_DeviceInit() itself for a
 *      central-only image.
 *   5. Events reach scan_event() over two distinct routes, both checked
 *      against the shipped binary, and the difference matters for reading the
 *      counters:
 *        - Scan results. GAPRole_CentralStartDiscovery() fills
 *          gapDevDiscReq_t.taskID from the Central role's own task id
 *          (`gapCentralRoleTaskId`), so GAP_DEVICE_INFO_EVENT (0x0D) and
 *          GAP_DEVICE_DISCOVERY_EVENT (0x01) are posted straight to
 *          GAPRole_CentralProcessEvent(), whose generic dispatch calls the
 *          registered eventCB for every message. These never pass through the
 *          Peripheral role.
 *        - GAP_DEVICE_INIT_DONE_EVENT. GAP keeps one "send messages here" byte
 *          and GAPRole_PeripheralEnable() already claimed it, so init-done
 *          lands in the *Peripheral* role task; because gapRole_MasterAndSlave
 *          is set, GAPRole_PeripheralProcessEvent() forwards it on to
 *          gapCentralTaskID. Init-done is the only event this module needs and
 *          the only one that takes that detour.
 *      So SYS_EVENT_MSG on this module's own task only ever carries stray
 *      messages; they are drained, never interpreted.
 *
 * Measured on hardware 2026-10-18 (observe image, `ble_diag_read.py
 * --observe`): `init_done_events` stayed 0 for a whole session while
 * `discovery_events` advanced at exactly 1.00/s and `device_info_events` at
 * ~45/s. So the device-init-done route above is *not* what starts the scan on
 * this library: the one-shot fallback timer in moepcb_ble_peerscan.c is. The
 * re-arm from GAP_DEVICE_DISCOVERY_EVENT then keeps it running.
 *    Not distinguished by that measurement: whether init-done never left the
 * Peripheral task, or was posted to this task as a plain message and dropped
 * by the SYS_EVENT_MSG drain below. Either way the fallback is load-bearing,
 * so do not delete it as "redundant" without re-reading `init_done_events`
 * after the removal.
 *
 * The module is compiled only by the observe target (-DMOEPCB_BLE_PEERSCAN,
 * see the Makefile). It owns its own TMOS task, does no blocking work, and
 * never touches the USB/WS2812/ADC paths: the WCH event callback is called
 * from the TMOS/GAP context, so it may only copy into the counters below.
 *
 * Statuses and counters are published over CMSIS-DAP vendor command 0x80/0x16
 * and decoded by:
 *
 *   python3 firmware/tools/ble_diag_read.py --observe
 *
 * A zero status is SUCCESS; nonzero is the raw WCH bStatus_t the stack
 * rejected; MOEPCB_BLE_SCAN_NOT_ATTEMPTED means that step never ran (so a
 * step that has not been reached can never be misread as SUCCESS).
 */

/* Number of uint32 values MoEPCB_BlePeerScanDiag() exposes (vendor 0x16).
 * Bounded by the 64-byte CMSIS-DAP v1 response: magic + 4 * 15 = 61 bytes. */
#define MOEPCB_BLE_PEERSCAN_DIAG_COUNT 15U

/* Written to every status word at module init; a status word that still holds
 * it was never reached. bStatus_t is one byte wide, so it cannot collide with
 * a real status. */
#define MOEPCB_BLE_SCAN_NOT_ATTEMPTED 0xFFFFFFFFUL

/* queue_status only: TMOS_ProcessEventRegister() returned INVALID_TASK_ID, so
 * tmos_set_event() was never reached. Kept distinct from NOT_ATTEMPTED so the
 * readout cannot confuse "could not register a task" with "never got that
 * far". */
#define MOEPCB_BLE_SCAN_NO_TMOS_TASK 0xFFFFFFF0UL

/* Readout indices. Kept as an enum so this file and the host decoder in
 * firmware/tools/ble_diag_read.py cannot drift silently. */
enum {
    MOEPCB_BLE_SCAN_INIT_STATUS = 0,    /* GAPRole_CentralInit() status           */
    MOEPCB_BLE_SCAN_DEVICE_START_STATUS,/* GAPRole_CentralStartDevice() status    */
    MOEPCB_BLE_SCAN_QUEUE_STATUS,       /* tmos_set_event() status; NO_TMOS_TASK if none */
    MOEPCB_BLE_SCAN_DISC_START_STATUS,  /* GAPRole_CentralStartDiscovery() status */
    MOEPCB_BLE_SCAN_INIT_DONE_EVENTS,   /* GAP_DEVICE_INIT_DONE_EVENT count       */
    MOEPCB_BLE_SCAN_DEVICE_INFO_EVENTS, /* GAP_DEVICE_INFO_EVENT count            */
    MOEPCB_BLE_SCAN_DISCOVERY_EVENTS,   /* GAP_DEVICE_DISCOVERY_EVENT count       */
    MOEPCB_BLE_SCAN_OTHER_EVENTS,       /* any other GAP opcode                   */
    MOEPCB_BLE_SCAN_LAST_RSSI,          /* int8 in a uint32 (host re-signs it)    */
    MOEPCB_BLE_SCAN_LAST_ADDR_TYPE,     /* GAP_ADDR_TYPE_DEFINES                  */
    MOEPCB_BLE_SCAN_LAST_ADDR_LOW,      /* address bytes 0..3, little-endian      */
    MOEPCB_BLE_SCAN_LAST_ADDR_HIGH,     /* address bytes 4..5                     */
    MOEPCB_BLE_SCAN_LAST_DATA_LEN,      /* reported advertisement data length     */
    MOEPCB_BLE_SCAN_LAST_DATA_LOW,      /* advertisement bytes 0..3               */
    MOEPCB_BLE_SCAN_LAST_DATA_HIGH,     /* advertisement bytes 4..7               */
};

/*
 * Initialize the Central role. Called by the runtime immediately after
 * GAPRole_PeripheralInit() and before any app profile is registered - see the
 * ordering note above. The status is published either way.
 */
void MoEPCB_BlePeerScanRoleInit(void);

/*
 * Register the scan task and start the Central role. Called by the runtime
 * after the Peripheral role is configured. Returns 0 on success, -1 if the
 * role was not initialized or the task could not be queued; the specific step
 * is in the readout either way.
 */
int MoEPCB_BlePeerScanStart(void);

/* One word of the readout; out-of-range indices return 0. */
uint32_t MoEPCB_BlePeerScanDiag(uint8_t index);

/* Accessors for a future LED effect. */
uint32_t MoEPCB_BlePeerScanCount(void);
int8_t MoEPCB_BlePeerScanLastRssi(void);

#endif /* MOEPCB_BLE_PEERSCAN_H */
