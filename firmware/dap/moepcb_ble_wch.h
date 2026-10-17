#ifndef MOEPCB_BLE_WCH_H
#define MOEPCB_BLE_WCH_H

#include <stdint.h>

#include "moepcb_ble_config.h"

typedef enum {
    MOEPCB_BLE_OFFLINE = 0,
    MOEPCB_BLE_INITIALIZING,
    MOEPCB_BLE_ADVERTISING,
    MOEPCB_BLE_SCANNING,
    MOEPCB_BLE_CONNECTING,
    MOEPCB_BLE_CONNECTED,
    MOEPCB_BLE_ERROR,
} moepcb_ble_state_t;

typedef enum {
    MOEPCB_BLE_EVENT_NONE = 0,
    MOEPCB_BLE_EVENT_ADVERTISING,
    MOEPCB_BLE_EVENT_SCANNING,
    MOEPCB_BLE_EVENT_CONNECTING,
    MOEPCB_BLE_EVENT_CONNECTED,
    MOEPCB_BLE_EVENT_DISCONNECTED,
    MOEPCB_BLE_EVENT_RX_DATA,
    MOEPCB_BLE_EVENT_TX_COMPLETE,
    MOEPCB_BLE_EVENT_ERROR,
} moepcb_ble_event_type_t;

/*
 * Fixed-size project-owned event record.  A reviewed WCH callback adapter may
 * copy into this record from interrupt context; application callbacks are
 * invoked later by MoEPCB_BleWchService(), never from the IRQ path.
 */
typedef struct {
    uint8_t type;
    uint8_t status;
    uint16_t connection_handle;
    uint16_t data_len;
    uint8_t data[MOEPCB_BLE_EVENT_PAYLOAD_MAX];
} moepcb_ble_wch_event_t;

typedef void (*moepcb_ble_wch_event_callback_t)(
    const moepcb_ble_wch_event_t *event);

/* Returned when the WCH package/API contract is not available. */
#define MOEPCB_BLE_WCH_INIT_BLOCKED (-2)

int MoEPCB_BleWchInit(void);
void MoEPCB_BleWchService(uint16_t budget);

/* BLE-only WCH V1.4 binding, implemented outside the host-test boundary. */
int MoEPCB_BleWchRuntimeInit(void);
void MoEPCB_BleWchRuntimeService(void);
moepcb_ble_state_t MoEPCB_BleWchState(void);
uint32_t MoEPCB_BleWchErrorCount(void);
uint32_t MoEPCB_BleWchConnectionGeneration(void);

/*
 * Bring-up telemetry from MoEPCB_BleWchRuntimeInit(). `stage` names the last
 * step entered, `detail` carries the raw code that step rejected (0 on
 * success). The running image publishes both over CMSIS-DAP vendor command
 * 0x80/0x12 so a failed bring-up can be located without a scope:
 *
 *   python3 firmware/tools/ble_diag_read.py
 *
 * Stage values are listed in firmware/dap/moepcb_ble_wch_runtime.c and in
 * firmware/tools/BLE_DIAG.md.
 */
uint8_t MoEPCB_BleWchDiagStage(void);
int32_t MoEPCB_BleWchDiagDetail(void);
uint32_t MoEPCB_BleWchDiagUpdates(void);

/* Project-owned ingress for the future, reviewed WCH callback binding. */
int MoEPCB_BleWchQueueEventFromIsr(const moepcb_ble_wch_event_t *event);
void MoEPCB_BleWchSetEventCallback(moepcb_ble_wch_event_callback_t callback);
uint32_t MoEPCB_BleWchDroppedEventCount(void);
int32_t MoEPCB_BleWchLastError(void);

#endif /* MOEPCB_BLE_WCH_H */
