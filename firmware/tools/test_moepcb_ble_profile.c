#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_ble_profile.h"
#include "moepcb_ble_transport.h"

/* Host boundary tests for the Task 4 Peripheral profile/transport
 * scaffolding.  No WCH symbols: profile + transport only. */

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

static void dummy_rx_cb(const uint8_t *data, uint16_t len)
{
    (void)data;
    (void)len;
}

static const uint8_t EXPECTED_NUS_LE[16] = {
    0x9EU, 0xCAU, 0xDCU, 0x24U, 0x0EU, 0xE5U, 0xA9U, 0xE0U,
    0x93U, 0xF3U, 0xA3U, 0xB5U, 0x01U, 0x00U, 0x40U, 0x6EU,
};

int main(void)
{
    const moepcb_ble_gatt_table_t *table;
    char name[MOEPCB_BLE_DEVICE_NAME_LEN];
    char small_name[MOEPCB_BLE_DEVICE_NAME_LEN - 1U];
    uint8_t uid6[6] = { 0x12U, 0x34U, 0x56U, 0x78U, 0x9AU, 0xBCU };
    uint8_t uid1[1] = { 0xABU };
    uint8_t adv[31];
    uint8_t adv_guard[32];
    uint8_t scan[31];
    uint8_t written;
    uint32_t before;
    uint8_t payload[45];
    uint8_t one = 0x55U;
    uint8_t chunk[3] = { 'a', 'b', 'c' };
    uint8_t rx_big[MOEPCB_BLE_ATT_MAX_PAYLOAD + 1];
    unsigned i;

    for (i = 0U; i < (unsigned)sizeof(payload); i++)
    {
        payload[i] = (uint8_t)('A' + (i % 26U));
    }
    memset(rx_big, 0x33, sizeof(rx_big));

    /* 1: init argument / BLOCKED contract. */
    assert(MoEPCB_BleProfileInit(0) == -1);
    assert(MoEPCB_BleProfileInit(dummy_rx_cb) == MOEPCB_BLE_PROFILE_BLOCKED);

    /* 2: GATT table descriptor. */
    table = MoEPCB_BleProfileGattTable();
    assert(strcmp(table->service_uuid, MOEPCB_BLE_NUS_SERVICE_UUID) == 0);
    assert(strcmp(table->rx_uuid, MOEPCB_BLE_NUS_RX_UUID) == 0);
    assert(strcmp(table->tx_uuid, MOEPCB_BLE_NUS_TX_UUID) == 0);
    assert(table->rx_props ==
           (uint8_t)(MOEPCB_BLE_CHAR_PROP_WRITE |
                     MOEPCB_BLE_CHAR_PROP_WRITE_WITHOUT_RESPONSE));
    assert(table->tx_props == MOEPCB_BLE_CHAR_PROP_NOTIFY);
    assert(table->max_connections == 1U);

    /* 3: device-name derivation. */
    assert(MoEPCB_BleProfileDeviceName(uid6, 6U, name, sizeof(name)) == 0);
    assert(strcmp(name, "MoEPCB-123456789ABC") == 0);
    assert(MoEPCB_BleProfileDeviceName(uid1, 1U, name, sizeof(name)) == 0);
    assert(strcmp(name, "MoEPCB-000000000000") == 0);
    assert(MoEPCB_BleProfileDeviceName(0, 0U, name, sizeof(name)) == 0);
    assert(strcmp(name, "MoEPCB-000000000000") == 0);
    assert(MoEPCB_BleProfileDeviceName(uid6, 6U, small_name,
                                       sizeof(small_name)) == -1);
    assert(MoEPCB_BleProfileDeviceName(uid6, 6U, 0, sizeof(name)) == -1);

    /* 4: advertising payload layout (29 bytes). */
    memset(adv, 0, sizeof(adv));
    assert(MoEPCB_BleProfileBuildAdvData(adv, sizeof(adv), &written) == 0);
    assert(written == 29U);
    assert(adv[0] == 0x02U && adv[1] == 0x01U && adv[2] == 0x06U);
    assert(adv[3] == 17U && adv[4] == 0x07U);
    assert(memcmp(&adv[5], EXPECTED_NUS_LE, 16) == 0);
    assert(adv[21] == 7U && adv[22] == 0x08U);
    assert(memcmp(&adv[23], "MoEPCB", 6) == 0);
    /* Short buffer: rejected, nothing written. */
    memset(adv_guard, 0xAA, sizeof(adv_guard));
    assert(MoEPCB_BleProfileBuildAdvData(adv_guard, 28U, &written) == -1);
    for (i = 0U; i < (unsigned)sizeof(adv_guard); i++)
    {
        assert(adv_guard[i] == 0xAAU);
    }
    assert(MoEPCB_BleProfileBuildAdvData(0, sizeof(adv), &written) == -1);

    /* 5: scan response carries the full name. */
    assert(MoEPCB_BleProfileBuildScanRespData("MoEPCB-123456789ABC", scan,
                                              sizeof(scan), &written) == 0);
    assert(written == 21U);
    assert(scan[0] == 20U && scan[1] == 0x09U);
    assert(memcmp(&scan[2], "MoEPCB-123456789ABC", 19) == 0);
    {
        char long_name[31];
        memset(long_name, 'N', 30);
        long_name[30] = '\0';
        assert(MoEPCB_BleProfileBuildScanRespData(long_name, scan,
                                                  sizeof(scan),
                                                  &written) == -1);
        assert(MoEPCB_BleProfileBuildScanRespData(0, scan, sizeof(scan),
                                                  &written) == -1);
        assert(MoEPCB_BleProfileBuildScanRespData("MoEPCB-123456789ABC", scan, 20U,
                                                  &written) == -1);
    }

    /* 6: retry gate consumes ADV_RETRY_DELAY_CALLS. */
    assert(MoEPCB_BleProfileAdvRetryReady() == 1U);
    assert(MoEPCB_BleProfileAdvRetryRemaining() == 0U);
    MoEPCB_BleProfileAdvRetryArm();
    assert(MoEPCB_BleProfileAdvRetryReady() == 0U);
    assert(MoEPCB_BleProfileAdvRetryRemaining() ==
           (uint32_t)MOEPCB_BLE_ADV_RETRY_DELAY_CALLS);
    for (i = 0U; i < 10U; i++)
    {
        MoEPCB_BleProfileAdvRetryTick();
    }
    assert(MoEPCB_BleProfileAdvRetryRemaining() ==
           (uint32_t)(MOEPCB_BLE_ADV_RETRY_DELAY_CALLS - 10U));
    assert(MoEPCB_BleProfileAdvRetryReady() == 0U);
    while (!MoEPCB_BleProfileAdvRetryReady())
    {
        MoEPCB_BleProfileAdvRetryTick();
    }
    assert(MoEPCB_BleProfileAdvRetryRemaining() == 0U);
    MoEPCB_BleProfileAdvRetryTick(); /* extra ticks saturate at zero */
    assert(MoEPCB_BleProfileAdvRetryRemaining() == 0U);
    assert(MoEPCB_BleProfileAdvRetryReady() == 1U);

    /* 7: transport baseline: disconnected sends are BLOCKED. */
    MoEPCB_BleTransportSetNotifyBackend(fake_backend);
    g_backend_busy = 0;
    assert(MoEPCB_BleTransportConnected() == 0U);
    assert(MoEPCB_BleTransportSend(payload, sizeof(payload)) ==
           MOEPCB_BLE_TRANSPORT_BLOCKED);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    assert(MoEPCB_BleTransportSend(0, 10U) == MOEPCB_BLE_TRANSPORT_ERR_ARG);
    assert(MoEPCB_BleTransportSend(payload, 0U) == MOEPCB_BLE_TRANSPORT_OK);

    /* 8: TX segmentation at the negotiated limit + completion flow. */
    MoEPCB_BleTransportOnConnect(0x0042U);
    assert(MoEPCB_BleTransportConnected() == 1U);
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    g_backend_calls = 0;
    assert(MoEPCB_BleTransportSend(payload, sizeof(payload)) ==
           MOEPCB_BLE_TRANSPORT_OK);
    assert(MoEPCB_BleTransportTxPendingCount() == 3U); /* 20+20+5 */
    assert(g_backend_calls == 1);                      /* head kicked once */
    assert(g_backend_last_handle == 0x0042U);
    assert(g_backend_last_len == 20U);
    /* Wrong-handle completion ignored. */
    MoEPCB_BleTransportOnNotifyComplete(0x0099U, 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 3U);
    assert(g_backend_calls == 1);
    /* Success retires silently. */
    before = MoEPCB_BleTransportTxErrorCount();
    MoEPCB_BleTransportOnNotifyComplete(0x0042U, 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 2U);
    assert(MoEPCB_BleTransportTxErrorCount() == before);
    assert(g_backend_calls == 2);
    /* Error status retires the chunk AND counts it: no silent loss. */
    MoEPCB_BleTransportOnNotifyComplete(0x0042U, 5U);
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    assert(MoEPCB_BleTransportTxErrorCount() == before + 1U);
    assert(g_backend_calls == 3);
    MoEPCB_BleTransportOnNotifyComplete(0x0042U, 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    /* Error completion with nothing in flight counts nothing. */
    before = MoEPCB_BleTransportTxErrorCount();
    MoEPCB_BleTransportOnNotifyComplete(0x0042U, 7U);
    assert(MoEPCB_BleTransportTxErrorCount() == before);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);

    /* 9: payload-limit setter: zero ignored, oversize clamped. */
    MoEPCB_BleTransportSetPayloadLimit(0U);
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    MoEPCB_BleTransportSetPayloadLimit(100U);
    assert(MoEPCB_BleTransportPayloadLimit() == 100U);
    MoEPCB_BleTransportSetPayloadLimit(1000U);
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_MAX_PAYLOAD);

    /* 10: busy backend: no spin, progress on later events. */
    MoEPCB_BleTransportOnConnect(7U); /* also resets limit to default */
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    g_backend_busy = 1;
    g_backend_calls = 0;
    assert(MoEPCB_BleTransportSend(&one, 1U) == MOEPCB_BLE_TRANSPORT_OK);
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    assert(g_backend_calls == 1); /* one attempt, head stays queued */
    g_backend_busy = 0;
    MoEPCB_BleTransportOnNotifyComplete(7U, 0U); /* idle kick, no in-flight */
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    assert(g_backend_calls == 2);
    MoEPCB_BleTransportOnNotifyComplete(7U, 0U); /* retires the chunk */
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);

    /* 11: queue-full Send returns BUSY and counts dropped chunks. */
    MoEPCB_BleTransportOnConnect(8U);
    g_backend_busy = 1;
    for (i = 0U; i < (unsigned)MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH; i++)
    {
        assert(MoEPCB_BleTransportSend(&one, 1U) == MOEPCB_BLE_TRANSPORT_OK);
    }
    assert(MoEPCB_BleTransportTxPendingCount() ==
           (uint16_t)MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH);
    before = MoEPCB_BleTransportTxDroppedCount();
    assert(MoEPCB_BleTransportSend(payload, sizeof(payload)) ==
           MOEPCB_BLE_TRANSPORT_BUSY);
    /* 45 bytes at limit 20 = 3 chunks dropped, queue untouched. */
    assert(MoEPCB_BleTransportTxDroppedCount() == before + 3U);
    assert(MoEPCB_BleTransportTxPendingCount() ==
           (uint16_t)MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH);
    g_backend_busy = 0;
    MoEPCB_BleTransportOnNotifyComplete(8U, 0U); /* kick idle queue */
    while (MoEPCB_BleTransportTxPendingCount() > 0U)
    {
        MoEPCB_BleTransportOnNotifyComplete(8U, 0U);
    }

    /* 12: disconnect semantics + retry gate armed by disconnect. */
    assert(MoEPCB_BleTransportSend(&one, 1U) == MOEPCB_BLE_TRANSPORT_OK);
    MoEPCB_BleTransportOnDisconnect(0x1234U); /* wrong handle: ignored */
    assert(MoEPCB_BleTransportConnected() == 1U);
    assert(MoEPCB_BleTransportTxPendingCount() == 1U);
    before = MoEPCB_BleProfileDisconnectCount();
    MoEPCB_BleTransportOnDisconnect(8U);
    MoEPCB_BleProfileOnDisconnect();
    assert(MoEPCB_BleTransportConnected() == 0U);
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
    assert(MoEPCB_BleTransportPayloadLimit() ==
           (uint16_t)MOEPCB_BLE_ATT_DEFAULT_PAYLOAD);
    assert(MoEPCB_BleProfileDisconnectCount() == before + 1U);
    assert(MoEPCB_BleProfileAdvRetryReady() == 0U);
    assert(MoEPCB_BleProfileAdvRetryRemaining() ==
           (uint32_t)MOEPCB_BLE_ADV_RETRY_DELAY_CALLS);

    /* 13: RX writes are gated on the live connection handle. */
    assert(MoEPCB_BleTransportOnRxWrite(8U, chunk, sizeof(chunk)) == -2);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 4U) == 0U);
    MoEPCB_BleTransportOnConnect(9U);
    assert(MoEPCB_BleTransportOnRxWrite(10U, chunk, sizeof(chunk)) == -2);
    assert(MoEPCB_BleTransportOnRxWrite(9U, 0, 5U) == -1);
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(rx_big)) == -1);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 4U) == 0U);
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(chunk)) == 0);
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, 0U) == 0);
    assert(MoEPCB_BleTransportOnRxWrite(10U, chunk, 0U) == -2);
    assert(MoEPCB_BleTransportDrainRx(0, 4U) == 0U);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 0U) == 0U);
    g_rx_delivered = 0;
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 4U) == 1U);
    assert(g_rx_delivered == 1U);
    assert(g_rx_last_len == sizeof(chunk));
    assert(memcmp(g_rx_last, chunk, sizeof(chunk)) == 0);
    /* RX overflow drops newest and counts. */
    for (i = 0U; i < (unsigned)MOEPCB_BLE_TRANSPORT_RX_QUEUE_DEPTH; i++)
    {
        assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(chunk)) == 0);
    }
    before = MoEPCB_BleTransportRxDroppedCount();
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(chunk)) == 1);
    assert(MoEPCB_BleTransportRxDroppedCount() == before + 1U);
    g_rx_delivered = 0;
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 2U) == 2U);
    assert(g_rx_delivered == 2U);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 10U) == 2U);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 10U) == 0U);
    /* Reconnect clears stale RX. */
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(chunk)) == 0);
    assert(MoEPCB_BleTransportOnRxWrite(9U, chunk, sizeof(chunk)) == 0);
    MoEPCB_BleTransportOnConnect(11U);
    assert(MoEPCB_BleTransportDrainRx(rx_cb, 10U) == 0U);
    MoEPCB_BleTransportOnDisconnect(11U);

    printf("moepcb_ble_profile/transport host boundary tests: PASS\n");
    return 0;
}
