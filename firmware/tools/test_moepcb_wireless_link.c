#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "moepcb_link_protocol.h"
#include "moepcb_ble_transport.h"
#include "moepcb_wireless_link.h"
#include "moepcb_ble_config.h"

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
#include "moepcb_ble_central.h"
#endif

/* Host tests for the Task 6 wireless link: bounded queues, consumed-count
 * parser integration, unknown-type errors, idempotent/non-idempotent
 * duplicates, and stop-and-wait request/response.  No WCH symbols. */

#define HANDLE 0x0042U

static int g_backend_busy;
static int g_backend_complete_sync;
static unsigned g_backend_calls;
static uint8_t g_log[8192];
static uint16_t g_log_lens[128];
static unsigned g_log_calls;
static uint16_t g_log_total;

static int fake_backend(uint16_t conn_handle, const uint8_t *data,
                        uint16_t len)
{
    unsigned i;

    (void)conn_handle;
    g_backend_calls++;
    if (g_log_calls < 128U && (uint32_t)g_log_total + len <= sizeof(g_log))
    {
        g_log_lens[g_log_calls++] = len;
        for (i = 0U; i < len; i++)
        {
            g_log[g_log_total++] = data[i];
        }
    }
    if (g_backend_busy)
    {
        return 1;
    }
    if (g_backend_complete_sync)
    {
        /* Mimic the WCH V1.4 adapter: completion is reported from inside
         * the send call, before the transport caller regains control. */
        MoEPCB_BleTransportOnNotifyComplete(conn_handle, 0U);
    }
    return 0;
}

static void log_reset(void)
{
    g_backend_calls = 0U;
    g_log_calls = 0U;
    g_log_total = 0U;
}

static void drain_transport(void)
{
    unsigned guard = 128U;

    MoEPCB_BleTransportOnNotifyComplete(HANDLE, 0); /* kick when idle */
    while (MoEPCB_BleTransportTxPendingCount() > 0U && guard-- > 0U)
    {
        MoEPCB_BleTransportOnNotifyComplete(HANDLE, 0);
    }
    assert(MoEPCB_BleTransportTxPendingCount() == 0U);
}

static uint16_t encode_raw(uint8_t type, uint8_t flags, uint8_t seq,
                           const uint8_t *payload, uint16_t len,
                           uint8_t *out)
{
    moepcb_link_frame_t frame;
    uint16_t out_len = 0U;
    uint16_t i;

    frame.version = MOEPCB_LINK_VERSION;
    frame.type = type;
    frame.flags = flags;
    frame.seq = seq;
    frame.payload_len = len;
    for (i = 0U; i < len; i++)
    {
        frame.payload[i] = payload[i];
    }
    assert(MoEPCB_LinkEncode(&frame, out, MOEPCB_LINK_MAX_FRAME, &out_len) == 0);
    return out_len;
}

static void inject(const uint8_t *bytes, uint16_t len)
{
    assert(MoEPCB_BleTransportOnRxWrite(HANDLE, bytes, len) == 0);
}

static unsigned g_cmd_calls;
static uint8_t g_cmd_last_type;

static int test_cmd_handler(uint8_t type, const uint8_t *req_payload,
                            uint16_t req_len, uint8_t *resp_type_out,
                            uint8_t *resp_payload, uint16_t *resp_len)
{
    g_cmd_calls++;
    g_cmd_last_type = type;
    if (type == MOEPCB_LINK_TYPE_COMMAND)
    {
        static const uint8_t ok[2] = { 'o', 'k' };

        (void)req_payload;
        (void)req_len;
        if (*resp_len < 2U)
        {
            return -1;
        }
        *resp_type_out = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
        resp_payload[0] = ok[0];
        resp_payload[1] = ok[1];
        *resp_len = 2U;
        return 0;
    }
    return -1;
}

static unsigned g_resp_calls;
static uint8_t g_resp_last_type;
static uint8_t g_resp_last_seq;

static void test_resp_handler(uint8_t type, uint8_t seq,
                              const uint8_t *payload, uint16_t len)
{
    (void)payload;
    (void)len;
    g_resp_calls++;
    g_resp_last_type = type;
    g_resp_last_seq = seq;
}

static void tick(unsigned n)
{
    unsigned i;

    for (i = 0U; i < n; i++)
    {
        MoEPCB_WirelessLinkService(1U);
    }
}

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
static const uint8_t c_peer_addr[6] = { 0xA1U, 0xB2U, 0xC3U,
                                        0xD4U, 0xE5U, 0xF6U };

/* Drive the Central to link-up discovery (CONNECTED, MTU/CCCD pending). */
static void walk_to_connected(void)
{
    MoEPCB_BleCentralStart();
    MoEPCB_BleCentralOnScanResult(0U, c_peer_addr, 1, "MoEPCB-ABCD");
    MoEPCB_BleCentralOnConnected(HANDLE);
    MoEPCB_BleCentralOnServicesDiscovered(HANDLE, 0U, 0x10U);
    MoEPCB_BleCentralOnCharacteristicsDiscovered(HANDLE, 0U, 0x11U, 0x12U);
    MoEPCB_BleCentralOnDescriptorsDiscovered(HANDLE, 0U, 0x13U);
}

/* Complete MTU + CCCD: the only state where Central frames may flow. */
static void walk_finish_ready(void)
{
    MoEPCB_BleCentralOnMtuExchanged(HANDLE, 20U);
    MoEPCB_BleCentralOnCccdWriteComplete(HANDLE, 0U);
    assert(MoEPCB_BleCentralConnected() == 1);
}
#endif

static void test_connect(void)
{
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    /* Section 0 already walked to READY. */
    assert(MoEPCB_BleCentralConnected() == 1);
#else
    MoEPCB_BleTransportOnConnect(HANDLE);
#endif
}

static void test_reconnect(void)
{
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    walk_to_connected();
    walk_finish_ready();
#else
    MoEPCB_BleTransportOnConnect(HANDLE);
#endif
}

static void test_disconnect(void)
{
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    MoEPCB_BleCentralOnDisconnected(HANDLE);
#else
    MoEPCB_BleTransportOnDisconnect(HANDLE);
#endif
}

int main(void)
{
    uint8_t wire[MOEPCB_LINK_MAX_FRAME];
    uint16_t wire_len;
    uint8_t seq = 0U;
    moepcb_link_stats_t stats;
    uint32_t before;
    unsigned i;

    MoEPCB_BleTransportSetNotifyBackend(fake_backend);
    g_backend_busy = 0;
    assert(MoEPCB_WirelessLinkInit() == 0);
    assert(MoEPCB_WirelessLinkStats(0) == 1U);
    assert(MoEPCB_WirelessLinkStats(&stats) == 0U);

    /* 1: offline sends are BLOCKED and queue nothing. */
    assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 0U, &seq) ==
           MOEPCB_WIRELESS_LINK_BLOCKED);
    assert(MoEPCB_WirelessLinkSend(0x55U, 0U, 0, 0U, 0) ==
           MOEPCB_WIRELESS_LINK_ERR_ARG);

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    /* 0: link-up without READY still refuses frames (discovery pending). */
    walk_to_connected();
    assert(MoEPCB_BleTransportConnected() == 1U);
    assert(MoEPCB_BleCentralConnected() == 0);
    assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 0U, 0) ==
           MOEPCB_WIRELESS_LINK_BLOCKED);
    walk_finish_ready();
#endif
    assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 5U, 0) ==
           MOEPCB_WIRELESS_LINK_ERR_ARG);

    /* 2: connect edge; first frame of the generation carries 0x80. */
    test_connect();
    MoEPCB_WirelessLinkService(4U);
    log_reset();
    assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 0U, &seq) ==
           MOEPCB_WIRELESS_LINK_OK);
    assert(seq == 0U);
    MoEPCB_WirelessLinkService(4U);
    assert(g_log_calls == 1U && g_log_total == 10U);
    assert(g_log[0] == MOEPCB_LINK_SOF_0 && g_log[1] == MOEPCB_LINK_SOF_1);
    assert(g_log[3] == MOEPCB_LINK_TYPE_PING);
    assert((g_log[4] & MOEPCB_LINK_FLAG_CONNECTION_RESET) != 0U);
    /* The stamped flag must not invalidate the CRC. */
    {
        uint16_t crc = MoEPCB_LinkCrc16(&g_log[2],
                                        (uint16_t)(g_log_total - 4U));
        assert(crc == (uint16_t)(g_log[g_log_total - 2U] |
                                 ((uint16_t)g_log[g_log_total - 1U] << 8)));
    }
    assert(g_log[5] == 0U);
    drain_transport();
    /* Second frame is unflagged. */
    log_reset();
    assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, 0, 0U, &seq) ==
           MOEPCB_WIRELESS_LINK_OK);
    assert(seq == 1U);
    MoEPCB_WirelessLinkService(4U);
    assert((g_log[4] & MOEPCB_LINK_FLAG_CONNECTION_RESET) == 0U);
    drain_transport();

    /* 3: link TX full drops the newest frame and counts it. */
    g_backend_busy = 1;
    log_reset();
    assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
    {
        uint32_t tx_frames_before = stats.tx_frames;
        uint32_t tx_dropped_before = stats.tx_dropped;

        for (i = 0U; i < (unsigned)MOEPCB_LINK_TX_QUEUE_DEPTH; i++)
        {
            assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, 0, 0U,
                                           0) == MOEPCB_WIRELESS_LINK_OK);
        }
        /* Stalled backend still queues: link streams into the transport. */
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_BleTransportTxPendingCount() ==
               (uint16_t)MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH);
        /* Transport full: link entries now accumulate with no Service. */
        for (i = 0U; i < (unsigned)MOEPCB_LINK_TX_QUEUE_DEPTH; i++)
        {
            assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, 0, 0U,
                                           0) == MOEPCB_WIRELESS_LINK_OK);
        }
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, 0, 0U,
                                       0) == MOEPCB_WIRELESS_LINK_BUSY);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.tx_dropped == tx_dropped_before + 1U);
        g_backend_busy = 0;
        for (i = 0U; i < 4U; i++)
        {
            MoEPCB_WirelessLinkService(4U);
            drain_transport();
        }
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        /* 4 streamed while stalled + 4 held back = all 8 handed off. */
        assert(stats.tx_frames == tx_frames_before + 8U);
    }

    /* 4: two frames in one ATT chunk both dispatch (consumed drain). */
    {
        uint8_t two[2 * MOEPCB_LINK_MAX_FRAME];
        uint16_t first_len;
        uint16_t second_len;

        MoEPCB_WirelessLinkSetCommandHandler(test_cmd_handler);
        g_cmd_calls = 0U;
        first_len = encode_raw(MOEPCB_LINK_TYPE_PING, 0U, 0x10U, 0, 0U,
                               two);
        second_len =
            encode_raw(MOEPCB_LINK_TYPE_PING, 0U, 0x11U, 0, 0U,
                       &two[first_len]);
        log_reset();
        inject(two, (uint16_t)(first_len + second_len));
        MoEPCB_WirelessLinkService(4U);
        /* Default handler was replaced: unknown-to-it PING declines. */
        assert(g_cmd_calls == 2U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.unknown_types == 2U);
        drain_transport();
    }

    /* 5: fragmented frame across two writes reassembles. */
    {
        uint8_t full[MOEPCB_LINK_MAX_FRAME];
        uint16_t full_len;
        uint32_t rx_before;

        full_len = encode_raw(MOEPCB_LINK_TYPE_EVENT, 0U, 0x12U, 0, 0U,
                              full);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        rx_before = stats.rx_frames;
        inject(full, 4U);
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.rx_frames == rx_before); /* half frame: nothing yet */
        inject(&full[4], (uint16_t)(full_len - 4U));
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.rx_frames == rx_before + 1U);
        drain_transport();
    }

    /* 6: unknown type -> error reply, handler never runs. */
    {
        uint32_t unk_before;

        MoEPCB_WirelessLinkSetCommandHandler(test_cmd_handler);
        g_cmd_calls = 0U;
        wire_len = encode_raw(0x55U, 0U, 0x20U, 0, 0U, wire);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        unk_before = stats.unknown_types;
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(g_cmd_calls == 0U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.unknown_types == unk_before + 1U);
        assert(g_log_calls == 1U && g_log_total == 13U);
        assert(g_log[3] == MOEPCB_LINK_TYPE_ERROR);
        assert((g_log[4] & MOEPCB_LINK_FLAG_ERROR) != 0U);
        assert(g_log[5] == 0x20U); /* request sequence reused */
        assert(g_log[8] == MOEPCB_LINK_ERROR_UNKNOWN_TYPE);
        assert(g_log[9] == 0x55U);
        assert(g_log[10] == 0x20U);
        drain_transport();
    }

    /* 7: idempotent duplicate replays the cached PONG, handler runs once. */
    {
        uint32_t dup_before;

        /* Default handler (installed by Init): PING echo. */
        assert(MoEPCB_WirelessLinkInit() == 0);
        MoEPCB_WirelessLinkTestSimulateReconnect();
        g_cmd_calls = 0U;
        wire_len = encode_raw(MOEPCB_LINK_TYPE_PING,
                              MOEPCB_LINK_FLAG_CONNECTION_RESET, 0x30U,
                              (const uint8_t *)"hi", 2U, wire);
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.rx_frames == 1U);
        assert(g_log_calls == 1U);
        assert(g_log[3] == MOEPCB_LINK_TYPE_PONG && g_log[5] == 0x30U);
        assert(g_log_total == 12U);
        assert(g_log[8] == 'h' && g_log[9] == 'i');
        drain_transport();
        /* Same bytes again: DUPLICATE, cached PONG requeued, no handler. */
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        dup_before = stats.duplicates;
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.duplicates == dup_before + 1U);
        assert(stats.rx_frames == 2U);
        assert(g_log_calls == 1U && g_log_total == 12U);
        assert(g_log[3] == MOEPCB_LINK_TYPE_PONG && g_log[5] == 0x30U);
        drain_transport();
    }

    /* 8: non-idempotent duplicate nacks without rerunning the command. */
    {
        uint32_t dup_before;

        assert(MoEPCB_WirelessLinkInit() == 0);
        MoEPCB_WirelessLinkSetCommandHandler(test_cmd_handler);
        MoEPCB_WirelessLinkTestSimulateReconnect();
        g_cmd_calls = 0U;
        wire_len = encode_raw(MOEPCB_LINK_TYPE_COMMAND, 0U, 0x40U, 0, 0U,
                              wire);
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(g_cmd_calls == 1U && g_cmd_last_type == MOEPCB_LINK_TYPE_COMMAND);
        assert(g_log_calls == 1U);
        assert(g_log[3] == MOEPCB_LINK_TYPE_COMMAND_RESPONSE);
        assert(g_log[5] == 0x40U);
        drain_transport();
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        dup_before = stats.duplicates;
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(g_cmd_calls == 1U); /* handler did NOT run twice */
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.duplicates == dup_before + 1U);
        assert(g_log_calls == 1U && g_log_total == 13U);
        assert(g_log[3] == MOEPCB_LINK_TYPE_ERROR);
        assert((g_log[4] & MOEPCB_LINK_FLAG_DUPLICATE) != 0U);
        assert(g_log[8] == MOEPCB_LINK_ERROR_DUPLICATE);
        assert(g_log[9] == MOEPCB_LINK_TYPE_COMMAND);
        assert(g_log[10] == 0x40U);
        drain_transport();
    }

    /* 9: stale sequence is dropped and counted. */
    {
        uint32_t dup_before;

        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        dup_before = stats.duplicates;
        before = g_cmd_calls;
        /* Last accepted was 0x40; delta 0x80 is exactly stale. */
        wire_len = encode_raw(MOEPCB_LINK_TYPE_COMMAND, 0U, 0xC0U, 0, 0U,
                              wire);
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(g_cmd_calls == before);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.duplicates == dup_before + 1U);
        assert(g_log_calls == 0U);
    }

    /* 10: CRC failure counts and dispatches nothing. */
    {
        uint32_t crc_before;

        wire_len = encode_raw(MOEPCB_LINK_TYPE_PING, 0U, 0x41U, 0, 0U,
                              wire);
        wire[wire_len - 1U] ^= 0xFFU;
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        crc_before = stats.parser_crc_errors;
        before = stats.rx_frames;
        log_reset();
        inject(wire, wire_len);
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.parser_crc_errors == crc_before + 1U);
        assert(stats.rx_frames == before);
        assert(g_log_calls == 0U);
    }

    /* 11: request/response with same-seq retry, then matched reply. */
    {
        uint8_t req_seq = 0U;
        uint8_t pong[MOEPCB_LINK_MAX_FRAME];
        uint16_t pong_len;

        assert(MoEPCB_WirelessLinkInit() == 0);
        MoEPCB_WirelessLinkSetResponseHandler(test_resp_handler);
        g_resp_calls = 0U;
        log_reset();
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING,
                                       MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                       0, 0U, &req_seq) ==
               MOEPCB_WIRELESS_LINK_OK);
        /* Second outstanding request is refused (stop-and-wait). */
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING,
                                       MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                       0, 0U, 0) == MOEPCB_WIRELESS_LINK_BUSY);
        MoEPCB_WirelessLinkService(4U);
        assert(g_log[5] == req_seq);
        drain_transport();
        /* Silence until the timeout: exactly one same-seq retry. */
        tick((unsigned)MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS + 5U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.tx_retries == 1U);
        assert(stats.tx_timeouts == 0U);
        tick(4U);
        drain_transport();
        /* The retry kept the original bytes: identical 10-byte copies. */
        assert(g_log_total == 20U);
        assert(g_log_calls == 2U);
        assert(memcmp(&g_log[0], &g_log[10], 10) == 0);
        assert(g_log[15] == req_seq);
        /* Matching reply clears the pending request. */
        pong_len = encode_raw(MOEPCB_LINK_TYPE_PONG, 0U, req_seq, 0, 0U,
                              pong);
        log_reset();
        inject(pong, pong_len);
        MoEPCB_WirelessLinkService(4U);
        assert(g_resp_calls == 1U);
        assert(g_resp_last_type == MOEPCB_LINK_TYPE_PONG);
        assert(g_resp_last_seq == req_seq);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.responses == 1U);
        /* No further retries once answered. */
        tick((unsigned)(2U * MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS));
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.tx_retries == 1U && stats.tx_timeouts == 0U);
        drain_transport();
    }

    /* 12: unanswered request exhausts retries and times out. */
    {
        uint32_t retries_before;

        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        before = stats.tx_timeouts;
        retries_before = stats.tx_retries;
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_COMMAND,
                                       MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                       0, 0U, 0) == MOEPCB_WIRELESS_LINK_OK);
        tick((unsigned)(5U * MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS));
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.tx_retries == retries_before +
                                     (uint32_t)MOEPCB_LINK_MAX_RETRIES);
        assert(stats.tx_timeouts == before + 1U);
        tick(4U);
        drain_transport();
    }

    /* 13: large frame streams across passes without truncation. */
    {
        uint8_t big[MOEPCB_LINK_MAX_PAYLOAD];

        assert(MoEPCB_WirelessLinkInit() == 0);
        for (i = 0U; i < sizeof(big); i++)
        {
            big[i] = (uint8_t)i;
        }
        log_reset();
        /* 100-byte payload = 110-byte frame = 6 chunks at limit 20. */
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, big, 100U,
                                       0) == MOEPCB_WIRELESS_LINK_OK);
        MoEPCB_WirelessLinkService(4U);
        /* Only free slots stream: head chunk on air, rest stays queued. */
        assert(g_log_total == 20U);
        drain_transport(); /* notify completions retire the 4 queued chunks */
        assert(g_log_total == 80U);
        MoEPCB_WirelessLinkService(4U);
        drain_transport();
        /* Whole frame on air across passes, nothing truncated or lost. */
        assert(g_log_total == 110U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(stats.tx_frames == 1U);
    }

    /* 14: disconnect flushes state; next link re-flags the first frame. */
    {
        test_disconnect();
        MoEPCB_WirelessLinkService(4U);
        assert(MoEPCB_WirelessLinkStats(&stats) == 0U);
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 0U, 0) ==
               MOEPCB_WIRELESS_LINK_BLOCKED);
        test_reconnect();
        MoEPCB_WirelessLinkService(4U);
        log_reset();
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_PING, 0U, 0, 0U,
                                       &seq) == MOEPCB_WIRELESS_LINK_OK);
        MoEPCB_WirelessLinkService(4U);
        assert((g_log[4] & MOEPCB_LINK_FLAG_CONNECTION_RESET) != 0U);
        {
            uint16_t crc = MoEPCB_LinkCrc16(&g_log[2],
                                            (uint16_t)(g_log_total - 4U));
            assert(crc == (uint16_t)(g_log[g_log_total - 2U] |
                                     ((uint16_t)g_log[g_log_total - 1U] << 8)));
        }
        drain_transport();
        test_disconnect();
    }

    /* 15: synchronous notify completion must not re-send the same chunk. */
    {
        uint8_t payload[4] = {1U, 2U, 3U, 4U};

        test_connect();
        MoEPCB_WirelessLinkService(4U);
        log_reset();
        g_backend_complete_sync = 1;
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, payload,
                                       4U, &seq) == MOEPCB_WIRELESS_LINK_OK);
        MoEPCB_WirelessLinkService(4U);
        assert(g_backend_calls == 1U);
        assert(g_log_calls == 1U);
        assert(MoEPCB_BleTransportTxPendingCount() == 0U);
        g_backend_complete_sync = 0;
        test_disconnect();
    }

    /* 16: a stack-busy head chunk is retried by the service kick. */
    {
        uint8_t payload[2] = {9U, 8U};

        test_connect();
        MoEPCB_WirelessLinkService(4U);
        log_reset();
        g_backend_busy = 1;
        assert(MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, payload,
                                       2U, &seq) == MOEPCB_WIRELESS_LINK_OK);
        MoEPCB_WirelessLinkService(4U);
        assert(g_backend_calls == 1U);
        assert(MoEPCB_BleTransportTxPendingCount() == 1U);
        g_backend_busy = 0;
        g_backend_complete_sync = 1;
        MoEPCB_BleTransportService();
        assert(g_backend_calls == 2U);
        assert(MoEPCB_BleTransportTxPendingCount() == 0U);
        g_backend_complete_sync = 0;
        test_disconnect();
    }

    printf("moepcb_wireless_link host tests: PASS\n");
    return 0;
}
