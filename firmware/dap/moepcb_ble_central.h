#ifndef MOEPCB_BLE_CENTRAL_H
#define MOEPCB_BLE_CENTRAL_H

/*
 * Project-owned BLE Central peer connection and GATT discovery boundary.
 *
 * State sequence (brief Step 1): IDLE -> SCANNING -> CONNECTING ->
 * CONNECTED/link-up discovery (DISCOVERING_SERVICES ->
 * DISCOVERING_CHARACTERISTICS -> DISCOVERING_DESCRIPTORS -> CONNECTED
 * with all handles known) -> READY, with ERROR for discovery/radio
 * failures.  READY is entered only after the service handle, the RX
 * handle, the TX handle and the CCCD handle are all valid, the MTU
 * exchange stored a negotiated payload limit, and TX notifications were
 * enabled.  CONNECTED means the GATT handles are known while the MTU
 * exchange and/or the CCCD subscription are still pending (link up,
 * discovery outstanding, frames not yet allowed); READY means "usable
 * UART link".
 *
 * This file contains no WCH stack declarations.  Scan initiation,
 * connection initiation, service/characteristic/descriptor discovery,
 * MTU exchange and CCCD writes belong to the guarded SDK binding (still
 * BLOCKED: no verified package).  Everything here is project-owned
 * intent/progress/filter state plus documented seams the future binding
 * drives; host-compilable (stdint only).
 *
 * Single-peer rule (brief Step 2): one active peer; a second
 * OnConnected while a link is up is rejected without disturbing the
 * first (stale-event counter incremented).
 *
 * Generation rule (brief Step 4): the connection generation increments
 * on every successful link.  Stale frames never survive a link change
 * because OnConnected/OnDisconnected reset the transport queues; events
 * carrying a non-live handle are ignored and counted.  The generation
 * counter is exposed for the future frame layer (Task 6) to tag frames.
 */

#include <stdint.h>

#include "moepcb_ble_profile.h"

typedef enum {
    MOEPCB_BLE_CENTRAL_IDLE = 0,
    MOEPCB_BLE_CENTRAL_SCANNING,
    MOEPCB_BLE_CENTRAL_CONNECTING,
    MOEPCB_BLE_CENTRAL_CONNECTED,
    MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES,
    MOEPCB_BLE_CENTRAL_DISCOVERING_CHARACTERISTICS,
    MOEPCB_BLE_CENTRAL_DISCOVERING_DESCRIPTORS,
    MOEPCB_BLE_CENTRAL_READY,
    MOEPCB_BLE_CENTRAL_ERROR,
} moepcb_ble_central_state_t;

/* Send result codes (mirror the transport contract). */
#define MOEPCB_BLE_CENTRAL_OK      0
#define MOEPCB_BLE_CENTRAL_BUSY    1
#define MOEPCB_BLE_CENTRAL_ERR_ARG (-1)
#define MOEPCB_BLE_CENTRAL_BLOCKED (-2)

/*
 * Start central operation.  With no link up this clears the peer slot
 * and any discovery progress, enters SCANNING (project-owned intent;
 * the radio scan start itself is SDK-bound) and returns
 * MOEPCB_BLE_CENTRAL_BLOCKED while the package is unavailable.  When a
 * link is up (link-up, discovery, READY, or ERROR with a live link)
 * the call leaves everything untouched and returns BLOCKED, so a stray
 * Start can never disturb a live peer or orphan the transport queues:
 * recover from a failed link by disconnecting first, then Start (which
 * re-enters SCANNING immediately, bypassing the Service retry gate).
 */
int MoEPCB_BleCentralStart(void);

/*
 * Cooperative service: ticks the bounded scan-retry backoff once per
 * call (IDLE/ERROR with no live link re-enter SCANNING when the gate
 * is ready; while a link is up the countdown is frozen and ERROR never
 * re-enters SCANNING, preserving the handle/state for OnDisconnected)
 * and drains at most budget queued RX chunks to the callback
 * registered with SetRxCallback.  Never blocks, never touches the
 * radio.
 */
void MoEPCB_BleCentralService(uint16_t budget);

/*
 * Usable-link test: nonzero only in READY (discovery complete,
 * notifications enabled).  A merely link-up Central (CONNECTING /
 * CONNECTED / DISCOVERING_*) reports 0: frames must wait for READY.
 */
int MoEPCB_BleCentralConnected(void);

/*
 * Queue data for the peer's RX characteristic via the shared transport.
 * Returns OK when every byte was queued, BUSY when the TX queue filled
 * (remainder dropped and counted, caller must not spin), ERR_ARG on
 * NULL data, BLOCKED when not READY (nothing is queued).  Zero-length
 * sends are a no-op returning OK.
 */
int MoEPCB_BleCentralSend(const uint8_t *data, uint16_t len);

/* RX consumer for peer TX notifications (may be NULL to detach). */
void MoEPCB_BleCentralSetRxCallback(moepcb_ble_rx_cb_t callback);

/*
 * Future SDK binding seams.  Every seam carrying a connection handle
 * applies only to the live handle; events for any other handle are
 * ignored and counted as stale, never applied to the link state.
 */

/* Scan report: filter (UUID first, name second), store peer, CONNECTING.
 * Callers must set has_service_uuid nonzero only after matching the
 * configured NUS service UUID from moepcb_ble_config.h in the
 * advertisement (never on name match alone).  name must be a
 * NUL-terminated copied buffer (possibly truncated), never a pointer
 * into raw length-prefixed advertisement data. */
void MoEPCB_BleCentralOnScanResult(uint8_t addr_type, const uint8_t *addr,
                                   int has_service_uuid, const char *name);

/* Link up: generation++, transport connect (drops older-generation
 * frames via queue reset), discovery progress cleared, first discovery
 * step outstanding.  Rejected while a link is already up. */
void MoEPCB_BleCentralOnConnected(uint16_t conn_handle);

/* Link down: transport disconnect (queue/handle/limit reset), handles
 * cleared, discovery stopped, peer slot cleared, scan retry armed. */
void MoEPCB_BleCentralOnDisconnected(uint16_t conn_handle);

/*
 * Discovery progress.  status 0 means the step succeeded; nonzero means
 * the procedure failed and moves the machine to ERROR with the scan
 * retry armed.  A zero status carrying a zero handle is treated as an
 * incomplete report and ignored (handles use 0 = "not yet discovered";
 * this is a project-owned progress sentinel, not a WCH handle value).
 * MTU and CCCD completion may arrive in either order; READY fires only
 * when handles, MTU and notification subscription are all in place.
 */
void MoEPCB_BleCentralOnServicesDiscovered(uint16_t conn_handle,
                                           uint8_t status,
                                           uint16_t svc_handle);
void MoEPCB_BleCentralOnCharacteristicsDiscovered(uint16_t conn_handle,
                                                 uint8_t status,
                                                 uint16_t rx_handle,
                                                 uint16_t tx_handle);
void MoEPCB_BleCentralOnDescriptorsDiscovered(uint16_t conn_handle,
                                             uint8_t status,
                                             uint16_t cccd_handle);
void MoEPCB_BleCentralOnMtuExchanged(uint16_t conn_handle,
                                     uint16_t payload_limit);
void MoEPCB_BleCentralOnCccdWriteComplete(uint16_t conn_handle,
                                          uint8_t status);

/*
 * Peer TX notification ingress: accepted only from the live handle
 * while a link is up, forwarded to the transport RX queue for later
 * delivery to the frame parser.  Returns the transport OnRxWrite code
 * (0 accepted, 1 RX full, -1 bad argument), or -2 when the handle is
 * stale or no link is up (nothing queued, counted as stale).
 * Not reentrant with Service's drain: the binding calls this from stack
 * context and Service from the cooperative main loop.
 */
int MoEPCB_BleCentralOnRxNotification(uint16_t conn_handle,
                                      const uint8_t *data, uint16_t len);

/* Notify-completion callback for the future GATT stack binding. */
void MoEPCB_BleCentralOnNotifyComplete(uint16_t conn_handle,
                                       uint8_t status);

/* Diagnostics. */
moepcb_ble_central_state_t MoEPCB_BleCentralState(void);
uint32_t MoEPCB_BleCentralConnectionGeneration(void);
uint16_t MoEPCB_BleCentralConnectionHandle(void);
uint32_t MoEPCB_BleCentralStaleEventCount(void);
uint8_t MoEPCB_BleCentralScanRetryReady(void);
uint32_t MoEPCB_BleCentralScanRetryRemaining(void);

#endif /* MOEPCB_BLE_CENTRAL_H */
