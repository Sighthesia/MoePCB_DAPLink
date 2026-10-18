#include "moepcb_ble_transport.h"

#include <string.h>

/*
 * Bounded transport queues.  Slots are sized for the largest negotiated
 * ATT payload so a full RX write always fits one slot.  Static cost is
 * (TX_DEPTH + RX_DEPTH) * ATT_MAX bytes, BLE-images only: these sources
 * are never part of ordinary runtime/VCP targets.
 */

typedef struct {
    uint16_t len;
    uint8_t data[MOEPCB_BLE_ATT_MAX_PAYLOAD];
} moepcb_ble_chunk_t;

static moepcb_ble_chunk_t g_tx_queue[MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH];
static moepcb_ble_chunk_t g_rx_queue[MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH];
static uint16_t g_tx_head;
static uint16_t g_tx_count;
static uint16_t g_rx_head;
static uint16_t g_rx_count;

static uint8_t g_connected;
static uint16_t g_conn_handle;
static uint16_t g_payload_limit = MOEPCB_BLE_ATT_DEFAULT_PAYLOAD;
static uint8_t g_tx_in_flight;
static uint32_t g_tx_dropped_count;
static uint32_t g_tx_error_count;
static uint32_t g_rx_dropped_count;
static moepcb_ble_notify_backend_t g_backend;

static void reset_queues(void)
{
    g_tx_head = 0U;
    g_tx_count = 0U;
    g_rx_head = 0U;
    g_rx_count = 0U;
    g_tx_in_flight = 0U;
}

static uint16_t tx_tail(void)
{
    return (uint16_t)((g_tx_head + g_tx_count) %
                      MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH);
}

static uint16_t rx_tail(void)
{
    return (uint16_t)((g_rx_head + g_rx_count) %
                      MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH);
}

/* Kick the head chunk when the link is idle and a backend is bound. */
static void kick_tx(void)
{
    int accepted;
    moepcb_ble_chunk_t *head;

    if ((!g_connected) || (g_backend == 0) || g_tx_in_flight ||
        (g_tx_count == 0U))
    {
        return;
    }
    head = &g_tx_queue[g_tx_head];
    /* Mark the chunk in flight *before* calling the backend.  The WCH V1.4
     * adapter reports completion synchronously from inside that call; if
     * the flag is still clear, OnNotifyComplete sees an "idle" queue and
     * re-enters kick_tx, sending the same bytes again until the stack's
     * notification buffers run out -- and leaves the chunk stuck. */
    g_tx_in_flight = 1U;
    accepted = g_backend(g_conn_handle, head->data, head->len);
    if (accepted != 0)
    {
        g_tx_in_flight = 0U;
    }
    /* Nonzero: stack busy -- head stays queued, no retry loop here. */
}

void MoEPCB_BleTransportSetNotifyBackend(moepcb_ble_notify_backend_t backend)
{
    g_backend = backend;
}

/*
 * Retry the head chunk after a transient stack-busy result.  The WCH V1.4
 * notification path can reject a chunk (one TX event per connection) while
 * the link has already handed over the whole frame; without this periodic
 * kick the rejected chunk would sit in the queue forever.
 */
void MoEPCB_BleTransportService(void)
{
    kick_tx();
}

void MoEPCB_BleTransportOnConnect(uint16_t conn_handle)
{
    g_connected = 1U;
    g_conn_handle = conn_handle;
    g_payload_limit = MOEPCB_BLE_ATT_DEFAULT_PAYLOAD;
    reset_queues();
}

void MoEPCB_BleTransportOnDisconnect(uint16_t conn_handle)
{
    if (!g_connected || (conn_handle != g_conn_handle))
    {
        return;
    }
    g_connected = 0U;
    g_conn_handle = 0U;
    g_payload_limit = MOEPCB_BLE_ATT_DEFAULT_PAYLOAD;
    reset_queues();
}

uint8_t MoEPCB_BleTransportConnected(void)
{
    return g_connected;
}

uint16_t MoEPCB_BleTransportConnectionHandle(void)
{
    return g_conn_handle;
}

uint16_t MoEPCB_BleTransportPayloadLimit(void)
{
    return g_payload_limit;
}

void MoEPCB_BleTransportSetPayloadLimit(uint16_t limit)
{
    if (limit == 0U)
    {
        return;
    }
    if (limit > MOEPCB_BLE_ATT_MAX_PAYLOAD)
    {
        limit = MOEPCB_BLE_ATT_MAX_PAYLOAD;
    }
    g_payload_limit = limit;
}

int MoEPCB_BleTransportSend(const uint8_t *data, uint16_t len)
{
    uint16_t offset = 0U;
    uint8_t dropped = 0U;

    if (data == 0)
    {
        return MOEPCB_BLE_TRANSPORT_ERR_ARG;
    }
    if (len == 0U)
    {
        return MOEPCB_BLE_TRANSPORT_OK;
    }
    if ((!g_connected) || (g_backend == 0))
    {
        return MOEPCB_BLE_TRANSPORT_BLOCKED;
    }
    while (offset < len)
    {
        uint16_t tail;
        moepcb_ble_chunk_t *slot;
        uint16_t remain = (uint16_t)(len - offset);
        uint16_t take = remain < g_payload_limit ? remain : g_payload_limit;

        if (g_tx_count >= MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH)
        {
            /*
             * Queue full: drop the rest of this Send.  Units are chunks,
             * not calls: count every segment that would still have been
             * queued from the unqueued remainder.
             */
            uint16_t dropped_remain = (uint16_t)(len - offset);
            uint16_t dropped_chunks =
                (uint16_t)((dropped_remain + g_payload_limit - 1U) /
                           g_payload_limit);
            g_tx_dropped_count += dropped_chunks;
            dropped = 1U;
            break;
        }
        tail = tx_tail();
        slot = &g_tx_queue[tail];
        memcpy(slot->data, &data[offset], take);
        slot->len = take;
        g_tx_count++;
        offset = (uint16_t)(offset + take);
    }
    kick_tx();
    return dropped ? MOEPCB_BLE_TRANSPORT_BUSY : MOEPCB_BLE_TRANSPORT_OK;
}

void MoEPCB_BleTransportOnNotifyComplete(uint16_t conn_handle, uint8_t status)
{
    if (!g_connected || (conn_handle != g_conn_handle))
    {
        return;
    }
    if (g_tx_in_flight && (g_tx_count > 0U))
    {
        g_tx_head = (uint16_t)((g_tx_head + 1U) %
                               MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH);
        g_tx_count--;
        /*
         * Bounded error behavior: a failed notify retires the chunk like
         * a success, but the loss is recorded, never silent.  No requeue:
         * the per-attempt stack state is already gone, and unbounded
         * stale retransmit is worse than a counted, explicit retry.
         */
        if (status != 0U)
        {
            g_tx_error_count++;
        }
    }
    g_tx_in_flight = 0U;
    kick_tx();
}

int MoEPCB_BleTransportOnRxWrite(uint16_t conn_handle, const uint8_t *data,
                                 uint16_t len)
{
    uint16_t tail;
    moepcb_ble_chunk_t *slot;

    if (data == 0)
    {
        return -1;
    }
    if (!g_connected || (conn_handle != g_conn_handle))
    {
        return -2;
    }
    if (len == 0U)
    {
        return 0;
    }
    if (len > MOEPCB_BLE_ATT_MAX_PAYLOAD)
    {
        return -1;
    }
    if (g_rx_count >= MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH)
    {
        g_rx_dropped_count++;
        return 1;
    }
    tail = rx_tail();
    slot = &g_rx_queue[tail];
    memcpy(slot->data, data, len);
    slot->len = len;
    g_rx_count++;
    return 0;
}

uint16_t MoEPCB_BleTransportDrainRx(moepcb_ble_rx_cb_t cb, uint16_t budget)
{
    uint16_t delivered = 0U;

    if ((cb == 0) || (budget == 0U))
    {
        return 0U;
    }
    while ((delivered < budget) && (g_rx_count > 0U))
    {
        moepcb_ble_chunk_t *slot = &g_rx_queue[g_rx_head];

        cb(slot->data, slot->len);
        g_rx_head = (uint16_t)((g_rx_head + 1U) %
                               MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH);
        g_rx_count--;
        delivered++;
    }
    return delivered;
}

uint32_t MoEPCB_BleTransportTxDroppedCount(void)
{
    return g_tx_dropped_count;
}

uint32_t MoEPCB_BleTransportTxErrorCount(void)
{
    return g_tx_error_count;
}

uint32_t MoEPCB_BleTransportRxDroppedCount(void)
{
    return g_rx_dropped_count;
}

uint16_t MoEPCB_BleTransportTxPendingCount(void)
{
    return g_tx_count;
}
