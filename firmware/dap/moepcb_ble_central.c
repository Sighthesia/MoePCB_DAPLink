#include "moepcb_ble_central.h"

#include <stddef.h>

#include "moepcb_ble_peer.h"
#include "moepcb_ble_transport.h"

/*
 * Project-owned Central peer/discovery state only.  No WCH symbols are
 * guessed or referenced here: scan/connect/discover/MTU/CCCD radio calls
 * belong in the guarded SDK section once a supplied package passes
 * check-ble-sdk and its exact API contract is recorded in
 * firmware/tools/BLE_SDK_LAYOUT.md.
 */

static moepcb_ble_central_state_t g_state = MOEPCB_BLE_CENTRAL_IDLE;
static moepcb_ble_rx_cb_t g_rx_callback;
static uint16_t g_conn_handle;
static uint8_t g_link_up;
static uint32_t g_generation;
static uint32_t g_stale_count;

/* Discovery progress: 0 = step outstanding/unknown, nonzero = confirmed. */
static uint16_t g_svc_handle;
static uint16_t g_rx_handle;
static uint16_t g_tx_handle;
static uint16_t g_cccd_handle;
static uint8_t g_mtu_done;
static uint8_t g_notify_enabled;

/* Bounded backoff between scan attempts after disconnect/failure.  Boot
 * state is armed (not ready): the gate only bounds Service-driven
 * re-entry to SCANNING, while MoEPCB_BleCentralStart enters SCANNING
 * directly and is never gated. */
static uint32_t g_scan_retry_remaining =
    (uint32_t)MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS;

static void clear_discovery(void)
{
    g_svc_handle = 0U;
    g_rx_handle = 0U;
    g_tx_handle = 0U;
    g_cccd_handle = 0U;
    g_mtu_done = 0U;
    g_notify_enabled = 0U;
}

static void arm_scan_retry(void)
{
    g_scan_retry_remaining =
        (uint32_t)MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS;
}

static void enter_error(void)
{
    g_state = MOEPCB_BLE_CENTRAL_ERROR;
    arm_scan_retry();
}

static void maybe_ready(void)
{
    if ((g_state == MOEPCB_BLE_CENTRAL_CONNECTED) && (g_svc_handle != 0U) &&
        (g_rx_handle != 0U) && (g_tx_handle != 0U) &&
        (g_cccd_handle != 0U) && g_mtu_done && g_notify_enabled)
    {
        g_state = MOEPCB_BLE_CENTRAL_READY;
    }
}

static uint8_t live_handle(uint16_t conn_handle)
{
    return (uint8_t)(g_link_up && (conn_handle == g_conn_handle));
}

int MoEPCB_BleCentralStart(void)
{
    if (g_link_up)
    {
        /*
         * A link is up (link-up, discovery, READY, or ERROR with a
         * live link): leave it entirely untouched.  Tearing down only
         * the bookkeeping here would orphan the transport queues and
         * the live handle, so recovery from a failed link is always
         * disconnect-first, then Start (or the bounded Service gate).
         */
        return MOEPCB_BLE_CENTRAL_BLOCKED;
    }
    MoEPCB_BlePeerClear();
    clear_discovery();
    g_conn_handle = 0U;
    g_state = MOEPCB_BLE_CENTRAL_SCANNING;
    /*
     * BLOCKED: the radio scan start needs the reviewed WCH headers.
     * Returning keeps USB DAP/LED serviceable and lets the caller
     * distinguish "link busy" (also -2, link untouched) from "no stack".
     */
    return MOEPCB_BLE_CENTRAL_BLOCKED;
}

void MoEPCB_BleCentralService(uint16_t budget)
{
    /*
     * The scan-retry gate only runs with no live link.  In ERROR with a
     * link still up the failed link's disconnect must clean up first:
     * the countdown stays frozen and ERROR never re-enters SCANNING
     * while g_link_up is set, so the live handle and discovery state
     * are preserved until OnDisconnected arms the bounded rescan.
     */
    if ((!g_link_up) && ((g_state == MOEPCB_BLE_CENTRAL_IDLE) ||
                         (g_state == MOEPCB_BLE_CENTRAL_ERROR)) &&
        (g_scan_retry_remaining > 0U))
    {
        g_scan_retry_remaining--;
    }
    if ((!g_link_up) && ((g_state == MOEPCB_BLE_CENTRAL_IDLE) ||
                         (g_state == MOEPCB_BLE_CENTRAL_ERROR)) &&
        (g_scan_retry_remaining == 0U))
    {
        g_state = MOEPCB_BLE_CENTRAL_SCANNING;
    }
    if (g_rx_callback != 0)
    {
        (void)MoEPCB_BleTransportDrainRx(g_rx_callback, budget);
    }
}

int MoEPCB_BleCentralConnected(void)
{
    return g_state == MOEPCB_BLE_CENTRAL_READY ? 1 : 0;
}

int MoEPCB_BleCentralSend(const uint8_t *data, uint16_t len)
{
    if (data == 0)
    {
        return MOEPCB_BLE_CENTRAL_ERR_ARG;
    }
    if (len == 0U)
    {
        return MOEPCB_BLE_CENTRAL_OK;
    }
    if (g_state != MOEPCB_BLE_CENTRAL_READY)
    {
        return MOEPCB_BLE_CENTRAL_BLOCKED;
    }
    return MoEPCB_BleTransportSend(data, len);
}

void MoEPCB_BleCentralSetRxCallback(moepcb_ble_rx_cb_t callback)
{
    g_rx_callback = callback;
}

void MoEPCB_BleCentralOnScanResult(uint8_t addr_type, const uint8_t *addr,
                                   int has_service_uuid, const char *name)
{
    if (g_state != MOEPCB_BLE_CENTRAL_SCANNING)
    {
        return;
    }
    if ((addr == 0) || (!MoEPCB_BlePeerMatchScan(has_service_uuid, name)))
    {
        return;
    }
    if (MoEPCB_BlePeerStore(addr_type, addr) != 0)
    {
        return;
    }
    g_state = MOEPCB_BLE_CENTRAL_CONNECTING;
}

void MoEPCB_BleCentralOnConnected(uint16_t conn_handle)
{
    if (g_link_up)
    {
        /* Second connection while one is active: reject, keep the first. */
        g_stale_count++;
        return;
    }
    g_link_up = 1U;
    g_conn_handle = conn_handle;
    g_generation++;
    clear_discovery();
    /* Transport reset drops any frames queued under an older generation. */
    MoEPCB_BleTransportOnConnect(conn_handle);
    g_state = MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES;
}

void MoEPCB_BleCentralOnDisconnected(uint16_t conn_handle)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    MoEPCB_BleTransportOnDisconnect(conn_handle);
    g_link_up = 0U;
    g_conn_handle = 0U;
    clear_discovery();
    MoEPCB_BlePeerClear();
    g_state = MOEPCB_BLE_CENTRAL_IDLE;
    arm_scan_retry();
}

void MoEPCB_BleCentralOnServicesDiscovered(uint16_t conn_handle,
                                           uint8_t status,
                                           uint16_t svc_handle)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    if (g_state != MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES)
    {
        g_stale_count++;
        return;
    }
    if ((status != 0U) || (svc_handle == 0U))
    {
        if (status != 0U)
        {
            enter_error();
        }
        /* Zero status with a zero handle is an incomplete report:
         * stay in the step, do not advance, do not fail. */
        return;
    }
    g_svc_handle = svc_handle;
    g_state = MOEPCB_BLE_CENTRAL_DISCOVERING_CHARACTERISTICS;
}

void MoEPCB_BleCentralOnCharacteristicsDiscovered(uint16_t conn_handle,
                                                 uint8_t status,
                                                 uint16_t rx_handle,
                                                 uint16_t tx_handle)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    if (g_state != MOEPCB_BLE_CENTRAL_DISCOVERING_CHARACTERISTICS)
    {
        g_stale_count++;
        return;
    }
    if ((status != 0U) || (rx_handle == 0U) || (tx_handle == 0U))
    {
        if (status != 0U)
        {
            enter_error();
        }
        return;
    }
    g_rx_handle = rx_handle;
    g_tx_handle = tx_handle;
    g_state = MOEPCB_BLE_CENTRAL_DISCOVERING_DESCRIPTORS;
}

void MoEPCB_BleCentralOnDescriptorsDiscovered(uint16_t conn_handle,
                                             uint8_t status,
                                             uint16_t cccd_handle)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    if (g_state != MOEPCB_BLE_CENTRAL_DISCOVERING_DESCRIPTORS)
    {
        g_stale_count++;
        return;
    }
    if ((status != 0U) || (cccd_handle == 0U))
    {
        if (status != 0U)
        {
            enter_error();
        }
        return;
    }
    g_cccd_handle = cccd_handle;
    g_state = MOEPCB_BLE_CENTRAL_CONNECTED;
    maybe_ready();
}

void MoEPCB_BleCentralOnMtuExchanged(uint16_t conn_handle,
                                     uint16_t payload_limit)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    MoEPCB_BleTransportSetPayloadLimit(payload_limit);
    g_mtu_done = 1U;
    maybe_ready();
}

void MoEPCB_BleCentralOnCccdWriteComplete(uint16_t conn_handle,
                                          uint8_t status)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    if (status != 0U)
    {
        enter_error();
        return;
    }
    g_notify_enabled = 1U;
    maybe_ready();
}

int MoEPCB_BleCentralOnRxNotification(uint16_t conn_handle,
                                      const uint8_t *data, uint16_t len)
{
    if ((!g_link_up) || (conn_handle != g_conn_handle))
    {
        g_stale_count++;
        return -2;
    }
    return MoEPCB_BleTransportOnRxWrite(conn_handle, data, len);
}

void MoEPCB_BleCentralOnNotifyComplete(uint16_t conn_handle, uint8_t status)
{
    if (!live_handle(conn_handle))
    {
        g_stale_count++;
        return;
    }
    MoEPCB_BleTransportOnNotifyComplete(conn_handle, status);
}

moepcb_ble_central_state_t MoEPCB_BleCentralState(void)
{
    return g_state;
}

uint32_t MoEPCB_BleCentralConnectionGeneration(void)
{
    return g_generation;
}

uint16_t MoEPCB_BleCentralConnectionHandle(void)
{
    return g_conn_handle;
}

uint32_t MoEPCB_BleCentralStaleEventCount(void)
{
    return g_stale_count;
}

uint8_t MoEPCB_BleCentralScanRetryReady(void)
{
    return g_scan_retry_remaining == 0U ? 1U : 0U;
}

uint32_t MoEPCB_BleCentralScanRetryRemaining(void)
{
    return g_scan_retry_remaining;
}
