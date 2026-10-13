#ifndef MOEPCB_BLE_TRANSPORT_H
#define MOEPCB_BLE_TRANSPORT_H

/*
 * Project-owned BLE UART transport: bounded TX/RX queues over the
 * Peripheral NUS characteristics.  No WCH symbols are referenced; the
 * radio handoff goes through a project-owned notify backend seam
 * (default NULL = no stack bound).  Host-compilable (stdint only).
 *
 * Progress rules (brief Step 3):
 * - TX segments use the negotiated ATT payload limit, never a fixed 20.
 * - At most one notify chunk is ever in flight; when the backend reports
 *   busy (the future WCH binding maps blePending / MSG_BUFFER_NOT_AVAIL
 *   to nonzero), the head chunk stays queued and progress resumes on the
 *   next Send, NotifyComplete, or Connect event.  No blocking retry loop.
 * - Disconnect resets both queues, the in-flight chunk, the connection
 *   handle and the payload limit, then re-advertising is SDK-bound.
 */

#include <stdint.h>

#include "moepcb_ble_profile.h"

/* Send result codes. */
#define MOEPCB_BLE_TRANSPORT_OK      0
#define MOEPCB_BLE_TRANSPORT_BUSY    1
#define MOEPCB_BLE_TRANSPORT_ERR_ARG (-1)
#define MOEPCB_BLE_TRANSPORT_BLOCKED (-2)

/*
 * Radio handoff seam.  The reviewed WCH binding will translate its notify
 * call here: return 0 when the stack accepted the chunk, nonzero when it
 * reported blePending, MSG_BUFFER_NOT_AVAIL, or an equivalent backpressure
 * / error condition.  Unit tests install a fake backend through the setter.
 */
typedef int (*moepcb_ble_notify_backend_t)(uint16_t conn_handle,
                                           const uint8_t *data,
                                           uint16_t len);

void MoEPCB_BleTransportSetNotifyBackend(moepcb_ble_notify_backend_t backend);

/* Connection lifecycle, driven by the future GAP event binding. */
void MoEPCB_BleTransportOnConnect(uint16_t conn_handle);
void MoEPCB_BleTransportOnDisconnect(uint16_t conn_handle);
uint8_t MoEPCB_BleTransportConnected(void);

/*
 * Negotiated ATT payload limit in bytes.  Starts at the default-20 value
 * from moepcb_ble_config.h; the future MTU-exchange handler narrows it via
 * the setter (0 is ignored, values above the max are clamped).
 */
uint16_t MoEPCB_BleTransportPayloadLimit(void);
void MoEPCB_BleTransportSetPayloadLimit(uint16_t limit);

/*
 * Queue data for TX Notify, segmented at the current payload limit.
 * Returns MOEPCB_BLE_TRANSPORT_OK when every byte was queued (the head
 * chunk is kicked when the link is idle), BUSY when the TX queue filled
 * and the remainder was dropped (counter incremented, caller must not
 * spin), ERR_ARG on NULL data, BLOCKED when not connected or with no
 * notify backend bound (nothing is queued).  Zero-length sends are a
 * no-op returning OK.
 */
int MoEPCB_BleTransportSend(const uint8_t *data, uint16_t len);

/*
 * Notify-completion callback for the future GATT stack binding.
 * A completion for the current handle retires the in-flight chunk and
 * kicks the next queued one; other handles are ignored.  Never blocks.
 */
void MoEPCB_BleTransportOnNotifyComplete(uint16_t conn_handle, uint8_t status);

/*
 * RX-write ingress for the future GATT write callback: copies one chunk
 * into the RX queue for later delivery to the frame parser.  Returns 0 on
 * success, 1 when the RX queue is full (newest chunk dropped, counter
 * incremented), -1 on NULL data or oversize length.  Zero-length writes
 * are a no-op returning 0.
 */
int MoEPCB_BleTransportOnRxWrite(const uint8_t *data, uint16_t len);

/*
 * Deliver queued RX chunks to the frame parser, at most budget chunks,
 * in FIFO order.  Returns the number of chunks delivered (0 when cb is
 * NULL, budget is 0, or the queue is empty).
 */
uint16_t MoEPCB_BleTransportDrainRx(moepcb_ble_rx_cb_t cb, uint16_t budget);

/* Diagnostics: cumulative drop counts and current TX backlog. */
uint32_t MoEPCB_BleTransportTxDroppedCount(void);
uint32_t MoEPCB_BleTransportRxDroppedCount(void);
uint16_t MoEPCB_BleTransportTxPendingCount(void);

#endif /* MOEPCB_BLE_TRANSPORT_H */
