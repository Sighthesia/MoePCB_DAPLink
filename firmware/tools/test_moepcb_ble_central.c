#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_ble_central.h"
#include "moepcb_ble_peer.h"
#include "moepcb_ble_transport.h"

/* Host boundary tests for the Task 5 Central peer/discovery scaffolding.
 * No WCH symbols: peer filter/record + project-owned state machine +
 * shared transport queues only. */

static int g_backend_calls;
static int g_backend_busy;
static uint16_t g_backend_last_handle;
static uint16_t g_backend_last_len;

static int fake_backend(uint16_t conn_handle, const uint8_t *data,
                        uint16_t len)
{
    (void)data;
    g_backend_calls++;
    g_backend_last_handle = conn_handle;
    g_backend_last_len = len;
    return g_backend_busy ? 1 : 0;
}

static unsigned g_rx_delivered;
static uint8_t g_rx_last[260];
static uint16_t g_rx_last_len;

static void rx_cb(const uint8_t *data, uint16_t len)
{
    uint16_t take = len;

    g_rx_delivered++;
    if (take > (uint16_t)sizeof(g_rx_last))
    {
        take = (uint16_t)sizeof(g_rx_last);
    }
    memcpy(g_rx_last, data, take);
    g_rx_last_len = take;
}

static const uint8_t PEER_ADDR[6] = { 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU };
static const uint8_t PEER_ADDR2[6] = { 0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U };

static void drain_scan_gate(void)
{
    while (!MoEPCB_BleCentralScanRetryReady())
    {
        MoEPCB_BleCentralService(0U);
    }
}

int main(void)
{
    uint8_t got[6];
    uint32_t stale_before;
    uint32_t gen_before;
    uint8_t tx_byte = 0x5AU;
    uint8_t chunk[3] = { 'x', 'y', 'z' };
    unsigned i;

    MoEPCB_BleTransportSetNotifyBackend(fake_backend);
    g_backend_busy = 0;
    MoEPCB_BleCentralSetRxCallback(rx_cb);

    /* 1: peer filter matrix (UUID first, name second). */
    assert(MoEPCB_BlePeerMatchScan(0, "MoEPCB-1234") == 0);
    assert(MoEPCB_BlePeerMatchScan(0, 0) == 0);
    assert(MoEPCB_BlePeerMatchScan(1, 0) == 0);
    assert(MoEPCB_BlePeerMatchScan(1, "") == 0);
    assert(MoEPCB_BlePeerMatchScan(1, "Other") == 0);
    assert(MoEPCB_BlePeerMatchScan(1, "MoEPCBX") == 0);
    assert(MoEPCB_BlePeerMatchScan(1, "moepcb-1234") == 0);
    assert(MoEPCB_BlePeerMatchScan(1, "MoEPCB-5678") == 1);
    assert(MoEPCB_BlePeerMatchScan(1, "MoEPCB-") == 1);
    assert(MoEPCB_BlePeerMatchScan(1, "MoEPCB") == 1);

    /* 2: peer store/get/clear. */
    assert(MoEPCB_BlePeerHasPeer() == 0U);
    assert(MoEPCB_BlePeerStore(1U, 0) == -1);
    assert(MoEPCB_BlePeerHasPeer() == 0U);
    assert(MoEPCB_BlePeerGetAddr(got) == -1);
    assert(MoEPCB_BlePeerStore(1U, PEER_ADDR) == 0);
    assert(MoEPCB_BlePeerHasPeer() == 1U);
    assert(MoEPCB_BlePeerAddrType() == 1U);
    assert(MoEPCB_BlePeerGetAddr(0) == -1);
    assert(MoEPCB_BlePeerGetAddr(got) == 0);
    assert(memcmp(got, PEER_ADDR, sizeof(got)) == 0);
    MoEPCB_BlePeerClear();
    assert(MoEPCB_BlePeerHasPeer() == 0U);
    assert(MoEPCB_BlePeerGetAddr(got) == -1);

    /* 3: boot state (gate armed, no auto-scan, sends blocked). */
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    assert(MoEPCB_BleCentralConnectionGeneration() == 0U);
    assert(MoEPCB_BleCentralConnected() == 0);
    assert(MoEPCB_BleCentralScanRetryReady() == 0U);
    assert(MoEPCB_BleCentralScanRetryRemaining() ==
           (uint32_t)MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS);
    assert(MoEPCB_BleCentralSend(0, 1U) == MOEPCB_BLE_CENTRAL_ERR_ARG);
    assert(MoEPCB_BleCentralSend(chunk, 0U) == MOEPCB_BLE_CENTRAL_OK);
    assert(MoEPCB_BleCentralSend(chunk, sizeof(chunk)) ==
           MOEPCB_BLE_CENTRAL_BLOCKED);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    /* Service alone never leaves IDLE while the boot gate is armed. */
    MoEPCB_BleCentralService(4U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);

    /* 4: Start enters SCANNING (radio start itself stays BLOCKED). */
    assert(MoEPCB_BleCentralStart() == MOEPCB_BLE_CENTRAL_BLOCKED);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);

    /* 5: scan filtering: NULL addr and non-peers ignored. */
    MoEPCB_BleCentralOnScanResult(0U, 0, 1, "MoEPCB-5678");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 0, "MoEPCB-5678");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 1, "Stranger");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    assert(MoEPCB_BlePeerHasPeer() == 0U);
    MoEPCB_BleCentralOnScanResult(1U, PEER_ADDR, 1, "MoEPCB-5678");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING);
    assert(MoEPCB_BlePeerHasPeer() == 1U);
    assert(MoEPCB_BlePeerAddrType() == 1U);
    assert(MoEPCB_BlePeerGetAddr(got) == 0);
    assert(memcmp(got, PEER_ADDR, sizeof(got)) == 0);
    /* Late scan reports outside SCANNING are ignored. */
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR2, 1, "MoEPCB-9999");
    assert(MoEPCB_BlePeerGetAddr(got) == 0);
    assert(memcmp(got, PEER_ADDR, sizeof(got)) == 0);

    /* 6: first link: generation 1, discovery at first step. */
    MoEPCB_BleCentralOnConnected(0x0021U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES);
    assert(MoEPCB_BleCentralConnectionGeneration() == 1U);
    assert(MoEPCB_BleCentralConnectionHandle() == 0x0021U);
    assert(MoEPCB_BleTransportConnected() == 1U);
    assert(MoEPCB_BleTransportConnectionHandle() == 0x0021U);
    assert(MoEPCB_BleCentralConnected() == 0);
    /* Second connection rejected without disturbing the first. */
    stale_before = MoEPCB_BleCentralStaleEventCount();
    MoEPCB_BleCentralOnConnected(0x0022U);
    assert(MoEPCB_BleCentralStaleEventCount() == stale_before + 1U);
    assert(MoEPCB_BleCentralConnectionGeneration() == 1U);
    assert(MoEPCB_BleCentralConnectionHandle() == 0x0021U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES);
    /* Stale discovery + out-of-order discovery ignored. */
    MoEPCB_BleCentralOnServicesDiscovered(0x0022U, 0U, 0x0010U);
    assert(MoEPCB_BleCentralStaleEventCount() == stale_before + 2U);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(0x0021U, 0U, 0x0012U,
                                                0x0014U);
    assert(MoEPCB_BleCentralStaleEventCount() == stale_before + 3U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES);

    /* 7: discovery walk; incomplete reports stall without failing. */
    MoEPCB_BleCentralOnServicesDiscovered(0x0021U, 0U, 0U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_SERVICES);
    MoEPCB_BleCentralOnServicesDiscovered(0x0021U, 0U, 0x0010U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_CHARACTERISTICS);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(0x0021U, 0U, 0x0012U, 0U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_CHARACTERISTICS);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(0x0021U, 0U, 0x0012U,
                                                0x0014U);
    assert(MoEPCB_BleCentralState() ==
           MOEPCB_BLE_CENTRAL_DISCOVERING_DESCRIPTORS);
    MoEPCB_BleCentralOnDescriptorsDiscovered(0x0021U, 0U, 0x0015U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTED);
    /* Handles known but MTU + subscription outstanding: not READY. */
    assert(MoEPCB_BleCentralConnected() == 0);
    assert(MoEPCB_BleCentralSend(chunk, sizeof(chunk)) ==
           MOEPCB_BLE_CENTRAL_BLOCKED);

    /* 8: MTU then CCCD subscription completes the link. */
    MoEPCB_BleCentralOnMtuExchanged(0x0022U, 100U); /* stale handle */
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    MoEPCB_BleCentralOnMtuExchanged(0x0021U, 100U);
    assert(MoEPCB_BleTransportPayloadLimit() == 100U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTED);
    MoEPCB_BleCentralOnCccdWriteComplete(0x0021U, 0U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_READY);
    assert(MoEPCB_BleCentralConnected() == 1);

    /* 9: TX in READY flows through the shared transport. */
    g_backend_calls = 0;
    assert(MoEPCB_BleCentralSend(chunk, sizeof(chunk)) ==
           MOEPCB_BLE_CENTRAL_OK);
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    assert(g_backend_calls == 1);
    assert(g_backend_last_handle == 0x0021U);
    assert(g_backend_last_len == sizeof(chunk));
    MoEPCB_BleCentralOnNotifyComplete(0x0022U, 0U); /* stale: ignored */
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    MoEPCB_BleCentralOnNotifyComplete(0x0021U, 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);

    /* 10: RX notifications reach the parser callback via Service. */
    assert(MoEPCB_BleCentralOnRxNotification(0x0022U, chunk,
                                             sizeof(chunk)) == -2);
    assert(MoEPCB_BleCentralOnRxNotification(0x0021U, 0, 3U) == -1);
    assert(MoEPCB_BleCentralOnRxNotification(0x0021U, chunk,
                                             sizeof(chunk)) == 0);
    assert(MoEPCB_BleCentralOnRxNotification(0x0021U, chunk,
                                             sizeof(chunk)) == 0);
    g_rx_delivered = 0;
    MoEPCB_BleCentralService(1U);
    assert(g_rx_delivered == 1U);
    assert(g_rx_last_len == sizeof(chunk));
    assert(memcmp(g_rx_last, chunk, sizeof(chunk)) == 0);
    MoEPCB_BleCentralService(4U);
    assert(g_rx_delivered == 2U);

    /* 11: Start while READY leaves the live link untouched. */
    assert(MoEPCB_BleCentralStart() == MOEPCB_BLE_CENTRAL_BLOCKED);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_READY);
    assert(MoEPCB_BleCentralConnected() == 1);

    /* 12: disconnect resets the link and arms the bounded scan retry. */
    MoEPCB_BleCentralOnDisconnected(0x0022U); /* wrong handle: ignored */
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_READY);
    gen_before = MoEPCB_BleCentralConnectionGeneration();
    MoEPCB_BleCentralOnDisconnected(0x0021U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    assert(MoEPCB_BleCentralConnected() == 0);
    assert(MoEPCB_BleTransportConnected() == 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    assert(MoEPCB_BlePeerHasPeer() == 0U);
    assert(MoEPCB_BleCentralConnectionGeneration() == gen_before);
    assert(MoEPCB_BleCentralScanRetryReady() == 0U);
    assert(MoEPCB_BleCentralScanRetryRemaining() ==
           (uint32_t)MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS);
    assert(MoEPCB_BleCentralOnRxNotification(0x0021U, chunk,
                                             sizeof(chunk)) == -2);
    for (i = 0U; i < 10U; i++)
    {
        MoEPCB_BleCentralService(0U);
    }
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    assert(MoEPCB_BleCentralScanRetryRemaining() ==
           (uint32_t)(MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS - 10U));
    drain_scan_gate();
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    assert(MoEPCB_BleCentralScanRetryReady() == 1U);

    /* 13: older-generation queued frames never survive a link change. */
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR2, 1, "MoEPCB");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING);
    MoEPCB_BleCentralOnConnected(0x0030U);
    assert(MoEPCB_BleCentralConnectionGeneration() == gen_before + 1U);
    MoEPCB_BleCentralOnServicesDiscovered(0x0030U, 0U, 0x0010U);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(0x0030U, 0U, 0x0012U,
                                                0x0014U);
    MoEPCB_BleCentralOnDescriptorsDiscovered(0x0030U, 0U, 0x0015U);
    MoEPCB_BleCentralOnMtuExchanged(0x0030U, 20U);
    MoEPCB_BleCentralOnCccdWriteComplete(0x0030U, 0U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_READY);
    g_backend_busy = 1; /* head stays queued: simulates backlog */
    assert(MoEPCB_BleCentralSend(&tx_byte, 1U) == MOEPCB_BLE_CENTRAL_OK);
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    g_backend_busy = 0;
    MoEPCB_BleCentralOnDisconnected(0x0030U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    drain_scan_gate();
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 1, "MoEPCB-ABCD");
    MoEPCB_BleCentralOnConnected(0x0031U);
    assert(MoEPCB_BleCentralConnectionGeneration() == gen_before + 2U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);

    /* 14: discovery failure enters ERROR with bounded recovery. */
    MoEPCB_BleCentralOnServicesDiscovered(0x0031U, 3U, 0U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    assert(MoEPCB_BleCentralConnected() == 0);
    assert(MoEPCB_BleCentralScanRetryReady() == 0U);
    MoEPCB_BleCentralOnDisconnected(0x0031U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    drain_scan_gate();
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    /* CCCD failure path. */
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 1, "MoEPCB-ABCD");
    MoEPCB_BleCentralOnConnected(0x0032U);
    MoEPCB_BleCentralOnServicesDiscovered(0x0032U, 0U, 0x0010U);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(0x0032U, 0U, 0x0012U,
                                                0x0014U);
    MoEPCB_BleCentralOnDescriptorsDiscovered(0x0032U, 0U, 0x0015U);
    MoEPCB_BleCentralOnMtuExchanged(0x0032U, 20U);
    MoEPCB_BleCentralOnCccdWriteComplete(0x0032U, 9U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    /* ERROR keeps the failed link up so its disconnect still cleans up;
     * tear it down before the next link (a new connect would be
     * rejected as a second connection while 0x0032 is live). */
    MoEPCB_BleCentralOnDisconnected(0x0032U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    drain_scan_gate();
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    /* ERROR Start with a live link leaves the link untouched. */
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 1, "MoEPCB-ABCD");
    MoEPCB_BleCentralOnConnected(0x0033U);
    MoEPCB_BleCentralOnServicesDiscovered(0x0033U, 9U, 0U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    assert(MoEPCB_BleCentralStart() == MOEPCB_BLE_CENTRAL_BLOCKED);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    assert(MoEPCB_BleCentralConnectionHandle() == 0x0033U);
    /* Disconnect-first recovery, then Start bypasses the gate. */
    MoEPCB_BleCentralOnDisconnected(0x0033U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    assert(MoEPCB_BleCentralScanRetryReady() == 0U);
    assert(MoEPCB_BleCentralStart() == MOEPCB_BLE_CENTRAL_BLOCKED);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);

    /* 15: ERROR with a live link never re-enters SCANNING via Service.
     * Force a discovery failure on a live link, tick Service well past
     * the retry gate, and require ERROR + the live handle to survive;
     * only the disconnect may return to IDLE and the bounded rescan. */
    MoEPCB_BleCentralOnScanResult(0U, PEER_ADDR, 1, "MoEPCB-ABCD");
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_CONNECTING);
    MoEPCB_BleCentralOnConnected(0x0034U);
    MoEPCB_BleCentralOnServicesDiscovered(0x0034U, 7U, 0U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    assert(MoEPCB_BleCentralConnectionHandle() == 0x0034U);
    assert(MoEPCB_BleCentralConnected() == 0);
    for (i = 0U;
         i < (unsigned)MOEPCB_BLE_CENTRAL_SCAN_RETRY_DELAY_CALLS + 10U;
         i++)
    {
        MoEPCB_BleCentralService(0U);
    }
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_ERROR);
    assert(MoEPCB_BleCentralConnectionHandle() == 0x0034U);
    assert(MoEPCB_BleCentralConnected() == 0);
    MoEPCB_BleCentralOnDisconnected(0x0034U);
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_IDLE);
    assert(MoEPCB_BleCentralScanRetryReady() == 0U);
    drain_scan_gate();
    assert(MoEPCB_BleCentralState() == MOEPCB_BLE_CENTRAL_SCANNING);
    assert(MoEPCB_BleCentralScanRetryReady() == 1U);

    printf("moepcb_ble_central/peer host boundary tests: PASS\n");
    return 0;
}
