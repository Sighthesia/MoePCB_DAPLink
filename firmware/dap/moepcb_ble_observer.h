#ifndef MOEPCB_BLE_OBSERVER_H
#define MOEPCB_BLE_OBSERVER_H

#include <stdint.h>

/*
 * Observer (scan-only) role for the WCH V1.4 runtime.
 *
 * The runtime is a Peripheral: it advertises and serves NUS to one Central.
 * Adding the Observer role answers the co-existence question for the planned
 * interactive LED effect - can the same image be connected *and* receive peer
 * advertisements (address + RSSI) - and, if it can, this module is also the
 * read side the effect will consume ("brighten when a peer board is near").
 *
 * The module is compiled only by the observe target (-DMOEPCB_BLE_OBSERVER, see
 * the Makefile). It owns its own TMOS task, does no blocking work, and never
 * touches the USB/WS2812/ADC paths: the WCH event callback is called from the
 * TMOS/GAP context, so it may only copy into the counters below.
 *
 * Bring-up is: the runtime finishes GAPRole_PeripheralInit() + advertising
 * data, then calls MoEPCB_BleObserverStart(); the Observer role is initialized
 * and started from a queued TMOS event, mirroring the vendor EVT Observer
 * example (vendor/ch32v20x/EVT/EXAM/BLE/Observer/APP/observer.c).
 *
 * Statuses and counters are published over CMSIS-DAP vendor command 0x80/0x16
 * and decoded by:
 *
 *   python3 firmware/tools/ble_diag_read.py --observe
 *
 * A zero status is SUCCESS; nonzero is the raw WCH bStatus_t the stack
 * rejected. The first step to read after a boot is MOEPCB_BLE_OBS_INIT_STATUS:
 * if it never becomes SUCCESS the stack did not accept a second role.
 */

/* Number of uint32 values MoEPCB_BleObserverDiag() exposes (vendor 0x16). */
#define MOEPCB_BLE_OBSERVER_DIAG_COUNT 15U

/* Readout indices. Kept as an enum so this file and the host decoder in
 * firmware/tools/ble_diag_read.py cannot drift silently. */
enum {
    MOEPCB_BLE_OBS_INIT_STATUS = 0,     /* GAPRole_ObserverInit() status          */
    MOEPCB_BLE_OBS_DEVICE_START_STATUS, /* GAPRole_ObserverStartDevice() status   */
    MOEPCB_BLE_OBS_QUEUE_STATUS,        /* tmos_set_event() status; FFFFFFFF = no task */
    MOEPCB_BLE_OBS_DISC_START_STATUS,   /* GAPRole_ObserverStartDiscovery() status */
    MOEPCB_BLE_OBS_INIT_DONE_EVENTS,    /* GAP_DEVICE_INIT_DONE_EVENT count       */
    MOEPCB_BLE_OBS_DEVICE_INFO_EVENTS,  /* GAP_DEVICE_INFO_EVENT count            */
    MOEPCB_BLE_OBS_DISCOVERY_EVENTS,    /* GAP_DEVICE_DISCOVERY_EVENT count       */
    MOEPCB_BLE_OBS_OTHER_EVENTS,        /* any other GAP opcode                   */
    MOEPCB_BLE_OBS_LAST_RSSI,           /* int8 in a uint32 (host re-signs it)    */
    MOEPCB_BLE_OBS_LAST_ADDR_TYPE,      /* GAP_ADDR_TYPE_DEFINES                  */
    MOEPCB_BLE_OBS_LAST_ADDR_LOW,       /* address bytes 0..3, little-endian      */
    MOEPCB_BLE_OBS_LAST_ADDR_HIGH,      /* address bytes 4..5                     */
    MOEPCB_BLE_OBS_LAST_DATA_LEN,       /* reported advertisement data length     */
    MOEPCB_BLE_OBS_LAST_DATA_LOW,       /* advertisement bytes 0..3               */
    MOEPCB_BLE_OBS_LAST_DATA_HIGH,      /* advertisement bytes 4..7               */
};

/*
 * Initialize and start the Observer role. Called by the runtime after the
 * Peripheral role is configured. Returns 0 on success, -1 if the stack did not
 * accept the role; the specific step is in the readout either way.
 */
int MoEPCB_BleObserverStart(void);

/* One word of the readout; out-of-range indices return 0. */
uint32_t MoEPCB_BleObserverDiag(uint8_t index);

/* Accessors for a future LED effect. */
uint32_t MoEPCB_BleObserverCount(void);
int8_t MoEPCB_BleObserverLastRssi(void);

#endif /* MOEPCB_BLE_OBSERVER_H */
