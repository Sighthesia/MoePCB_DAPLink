#ifndef MOEPCB_BLE_PROFILE_H
#define MOEPCB_BLE_PROFILE_H

/*
 * Project-owned BLE Peripheral GATT UART profile boundary.
 *
 * UUID decision (brief Step 1): NUS-compatible 128-bit UUIDs from the
 * approved wireless-link design (design section 3.2), already pinned as
 * MOEPCB_BLE_NUS_*_UUID in moepcb_ble_config.h.  The FFF0/FFF1 service
 * from qiogn/CH32V208RBT6-env-monitor was considered and rejected: it is
 * a telemetry profile, not a UART contract, and silently reusing it would
 * mislead host tools about RX-write/TX-notify semantics.
 *
 * If the supplied WCH package makes NUS impractical, this header must gain
 * a documented 128-bit custom UUID and the design/spec must be updated
 * before coding -- no silent substitution.
 *
 * This file contains no WCH stack declarations.  GATT registration,
 * advertising start/stop and the radio notify path belong to the guarded
 * SDK binding (still BLOCKED: no verified package).  Everything here is
 * pure project-owned data and helpers, host-compilable (stdint only).
 */

#include <stdint.h>

#include "moepcb_ble_config.h"

/* Callback invoked with one reassembled RX-write chunk for the frame parser. */
typedef void (*moepcb_ble_rx_cb_t)(const uint8_t *data, uint16_t len);

/* Returned while the WCH package/API contract is not available. */
#define MOEPCB_BLE_PROFILE_BLOCKED (-2)

/* Legacy advertising PDU cap; builders below never emit more than this. */
#define MOEPCB_BLE_ADV_MAX_BYTES 31U

/* "MoEPCB-" (7) + 4 hex digits + NUL. */
#define MOEPCB_BLE_DEVICE_NAME_LEN 12U

/* Standard GATT characteristic property bits used by the table descriptor. */
#define MOEPCB_BLE_CHAR_PROP_WRITE_WITHOUT_RESPONSE 0x04U
#define MOEPCB_BLE_CHAR_PROP_WRITE                  0x08U
#define MOEPCB_BLE_CHAR_PROP_NOTIFY                 0x10U

/* Intended GATT table: one service, RX (Write/WWR) + TX (Notify). */
typedef struct {
    const char *service_uuid;
    const char *rx_uuid;
    const char *tx_uuid;
    uint8_t rx_props;
    uint8_t tx_props;
    uint8_t max_connections;
} moepcb_ble_gatt_table_t;

/*
 * Register the RX consumer and (once the SDK contract is reviewed) register
 * the GATT table and start advertising.  Currently stores rx_cb and returns
 * MOEPCB_BLE_PROFILE_BLOCKED without touching any radio state.
 * Returns -1 when rx_cb is NULL.
 */
int MoEPCB_BleProfileInit(moepcb_ble_rx_cb_t rx_cb);

/* Project-owned GATT table descriptor (pure data, no stack registration). */
const moepcb_ble_gatt_table_t *MoEPCB_BleProfileGattTable(void);

/*
 * Derive "MoEPCB-XXXX" from the chip unique ID.  XXXX is the last two UID
 * bytes rendered as uppercase hex; short/NULL UIDs zero-pad so the name is
 * always stable and unique per board when a real UID is supplied.
 * Requires out != NULL and out_size >= MOEPCB_BLE_DEVICE_NAME_LEN.
 * Returns 0 on success, -1 on bad arguments.
 */
int MoEPCB_BleProfileDeviceName(const uint8_t *uid, uint8_t uid_len,
                                char *out, uint8_t out_size);

/*
 * Build the legacy advertising payload: Flags + Complete List of 128-bit
 * Service UUIDs (NUS) + Shortened Local Name ("MoEPCB").  The full
 * "MoEPCB-XXXX" name does not fit the 31-byte PDU next to a 128-bit UUID,
 * so it lives in the scan response (below) -- scanners must filter on the
 * service UUID, never on the name alone.
 * Returns 0 and sets *written on success, -1 on bad arguments or when
 * out_size is too small (nothing is written).
 */
int MoEPCB_BleProfileBuildAdvData(uint8_t *out, uint8_t out_size,
                                  uint8_t *written);

/*
 * Build the scan response payload: Complete Local Name ("MoEPCB-XXXX").
 * device_name must be NUL-terminated.  Same return contract as above.
 */
int MoEPCB_BleProfileBuildScanRespData(const char *device_name,
                                       uint8_t *out, uint8_t out_size,
                                       uint8_t *written);

/*
 * Project-owned disconnect hook: transport queues are reset by the
 * transport layer; this records the event for diagnostics and arms the
 * re-advertising retry gate below.
 */
void MoEPCB_BleProfileOnDisconnect(void);
uint32_t MoEPCB_BleProfileDisconnectCount(void);

/*
 * Bounded re-advertising retry gate (consumes
 * MOEPCB_BLE_ADV_RETRY_DELAY_CALLS).  This is a project-owned countdown
 * only: it never touches the radio.  The future SDK binding arms the gate
 * on disconnect (OnDisconnect does this), calls Tick once per cooperative
 * main-loop pass, and attempts the SDK advertising restart only when
 * Ready reports nonzero.  Initial state after boot is ready (no delay),
 * so the first advertising start is never gated.
 */
void MoEPCB_BleProfileAdvRetryArm(void);
void MoEPCB_BleProfileAdvRetryTick(void);
uint8_t MoEPCB_BleProfileAdvRetryReady(void);
uint32_t MoEPCB_BleProfileAdvRetryRemaining(void);

#endif /* MOEPCB_BLE_PROFILE_H */
