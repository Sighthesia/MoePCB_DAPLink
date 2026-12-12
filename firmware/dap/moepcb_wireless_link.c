#include "moepcb_wireless_link.h"

#include "moepcb_ble_transport.h"

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
#include "moepcb_ble_central.h"
#endif

/*
 * Bounded link state.  All storage is static: RX/TX queues sized by
 * moepcb_ble_config.h hold complete protocol frames, plus one cached
 * idempotent response and one outstanding request.  No heap, no WCH
 * calls, no USB/DAP/ADC/strip calls from any path below (brief Step 5).
 */

typedef struct {
    uint8_t data[MOEPCB_LINK_MAX_FRAME];
    uint16_t len;
    uint16_t sent;
    /* Queue identity for retransmission entries only: a matching (stale)
     * response invalidates all entries whose generation differs from the
     * active pending request's generation, so queued retransmission bytes
     * can never be sent after the answer has arrived. */
    uint8_t is_retry;
    uint32_t generation;
} link_tx_entry_t;

static moepcb_link_parser_t g_parser;
static moepcb_link_seq_state_t g_rx_seq;
static moepcb_link_frame_t g_rx_queue[MOEPCB_LINK_RX_QUEUE_DEPTH];
static uint16_t g_rx_head;
static uint16_t g_rx_count;
static link_tx_entry_t g_tx_queue[MOEPCB_LINK_TX_QUEUE_DEPTH];
static uint16_t g_tx_head;
static uint16_t g_tx_count;

static uint8_t g_next_seq;
static uint8_t g_need_reset;
static uint8_t g_connected;
static uint32_t g_ticks;
static moepcb_link_time_ms_t g_time_ms;

static uint8_t g_resp_cache[MOEPCB_LINK_MAX_FRAME];
static uint16_t g_resp_cache_len;
static uint8_t g_resp_cache_valid;
static uint8_t g_resp_cache_seq;
static uint8_t g_resp_cache_type;

static uint8_t g_pending_active;
static uint8_t g_pending_seq;
static uint8_t g_pending_type;
static uint8_t g_pending_data[MOEPCB_LINK_MAX_FRAME];
static uint16_t g_pending_len;
static uint32_t g_pending_deadline;
static uint32_t g_pending_retries;
static uint32_t g_pending_generation;

static moepcb_link_stats_t g_stats;
static moepcb_link_command_handler_t g_cmd_handler;
static moepcb_link_response_handler_t g_resp_handler;

static uint32_t link_now(void)
{
    return g_time_ms != 0 ? g_time_ms() : g_ticks;
}

static uint32_t link_timeout_span(void)
{
    return g_time_ms != 0 ? (uint32_t)MOEPCB_LINK_RESPONSE_TIMEOUT_MS
                          : (uint32_t)MOEPCB_LINK_RESPONSE_TIMEOUT_CALLS;
}

static uint16_t rx_tail(void)
{
    return (uint16_t)((g_rx_head + g_rx_count) %
                      MOEPCB_LINK_RX_QUEUE_DEPTH);
}

static uint16_t tx_tail(void)
{
    return (uint16_t)((g_tx_head + g_tx_count) %
                      MOEPCB_LINK_TX_QUEUE_DEPTH);
}

static uint8_t link_connected(void)
{
    if (!MoEPCB_BleTransportConnected())
    {
        return 0U;
    }
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    /* Frames must wait for discovery, not just link-up. */
    return MoEPCB_BleCentralConnected() ? 1U : 0U;
#else
    return 1U;
#endif
}

static uint8_t is_request_type(uint8_t type)
{
    return (uint8_t)(type == MOEPCB_LINK_TYPE_PING ||
                     type == MOEPCB_LINK_TYPE_COMMAND);
}

static uint8_t is_response_type(uint8_t type)
{
    return (uint8_t)(type == MOEPCB_LINK_TYPE_PONG ||
                     type == MOEPCB_LINK_TYPE_COMMAND_RESPONSE ||
                     type == MOEPCB_LINK_TYPE_ERROR);
}

static uint8_t is_known_type(uint8_t type)
{
    return (uint8_t)(is_request_type(type) || is_response_type(type) ||
                     type == MOEPCB_LINK_TYPE_EVENT);
}

static uint8_t is_idempotent(uint8_t type)
{
    return (uint8_t)(type == MOEPCB_LINK_TYPE_PING);
}

/* Queue raw encoded bytes; full queue drops the newest frame.  A successful
 * enqueue is the moment the connection-reset flag (if pending) is actually
 * applied: it is stamped onto the queued slot and cleared.  If the queue is
 * full nothing is stamped and the flag stays pending for the next attempt. */
static int tx_enqueue_raw_ex(const uint8_t *data, uint16_t len, uint8_t is_retry)
{
    link_tx_entry_t *slot;
    uint16_t i;

    if (g_tx_count >= MOEPCB_LINK_TX_QUEUE_DEPTH)
    {
        g_stats.tx_dropped++;
        return MOEPCB_WIRELESS_LINK_BUSY;
    }
    slot = &g_tx_queue[tx_tail()];
    for (i = 0U; i < len; i++)
    {
        slot->data[i] = data[i];
    }
    slot->len = len;
    slot->sent = 0U;
    slot->is_retry = is_retry;
    slot->generation = is_retry ? g_pending_generation : 0U;
    if (g_need_reset && len >= 10U)
    {
        /* The flags field is the fifth frame byte (index 4).  Reflect the
         * stamped bit into the caller-owned buffer as well so cached or
         * pending templates carry the same flag and remain byte-identical
         * on retransmission; only the successfully queued slot cleared
         * the pending state.
         *
         * The frame (and its CRC) was encoded before this stamp, so the
         * CRC must be recomputed over the modified body.  Otherwise the
         * first frame of every connection carries flags 0x80 with a CRC
         * over flags 0x00 and any conforming peer drops it. */
        uint8_t *caller_data = (uint8_t *)(uintptr_t)data;
        uint16_t crc;

        slot->data[4] |= MOEPCB_LINK_FLAG_CONNECTION_RESET;
        caller_data[4] |= MOEPCB_LINK_FLAG_CONNECTION_RESET;
        crc = MoEPCB_LinkCrc16(&slot->data[2], (uint16_t)(len - 4U));
        slot->data[len - 2U] = (uint8_t)(crc & 0xFFU);
        slot->data[len - 1U] = (uint8_t)(crc >> 8);
        crc = MoEPCB_LinkCrc16(&caller_data[2], (uint16_t)(len - 4U));
        caller_data[len - 2U] = (uint8_t)(crc & 0xFFU);
        caller_data[len - 1U] = (uint8_t)(crc >> 8);
        g_need_reset = 0U;
    }
    g_tx_count++;
    return MOEPCB_WIRELESS_LINK_OK;
}

static int tx_enqueue_raw(const uint8_t *data, uint16_t len)
{
    return tx_enqueue_raw_ex(data, len, 0U);
}

static int tx_enqueue_frame(uint8_t type, uint8_t flags, uint8_t seq,
                            const uint8_t *payload, uint16_t len)
{
    moepcb_link_frame_t frame;
    uint8_t encoded[MOEPCB_LINK_MAX_FRAME];
    uint16_t encoded_len = 0U;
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
    if (MoEPCB_LinkEncode(&frame, encoded, sizeof(encoded), &encoded_len) != 0)
    {
        return MOEPCB_WIRELESS_LINK_ERR_ARG;
    }
    return tx_enqueue_raw(encoded, encoded_len);
}

/* Error/duplicate reply reusing the request sequence. */
static void send_status_reply(uint8_t status, uint8_t req_type,
                              uint8_t req_seq)
{
    uint8_t payload[3];

    payload[0] = status;
    payload[1] = req_type;
    payload[2] = req_seq;
    (void)tx_enqueue_frame(MOEPCB_LINK_TYPE_ERROR,
                           (uint8_t)(MOEPCB_LINK_FLAG_ERROR |
                                     (status == MOEPCB_LINK_ERROR_DUPLICATE
                                          ? MOEPCB_LINK_FLAG_DUPLICATE
                                          : 0U)),
                           req_seq, payload, sizeof(payload));
}

/* Default command handler: PING echo only; never touches control paths. */
static int default_command_handler(uint8_t type, const uint8_t *req_payload,
                                   uint16_t req_len, uint8_t *resp_type_out,
                                   uint8_t *resp_payload, uint16_t *resp_len)
{
    uint16_t i;

    if (type != MOEPCB_LINK_TYPE_PING || resp_type_out == 0 ||
        resp_payload == 0 || resp_len == 0)
    {
        return -1;
    }
    if (req_len > *resp_len)
    {
        return -1;
    }
    if (req_len > 0U && req_payload == 0)
    {
        return -1;
    }
    *resp_type_out = MOEPCB_LINK_TYPE_PONG;
    for (i = 0U; i < req_len; i++)
    {
        resp_payload[i] = req_payload[i];
    }
    *resp_len = req_len;
    return 0;
}

/*
 * Transport RX fragment consumer.  Runs inside
 * MoEPCB_BleTransportDrainRx from WirelessLinkService (cooperative main
 * loop), never from IRQ/stack context.  Feeds the fragment through the
 * consumed-count parser until exhausted so back-to-back frames in one
 * ATT chunk are all dispatched.  Only touches link state.
 */
static void link_rx_fragment(const uint8_t *data, uint16_t len)
{
    uint16_t pos = 0U;
    /* Each pass consumes input or shrinks the bounded replay buffer;
     * the cap below is a hard termination guarantee for Service. */
    uint32_t guard = (uint32_t)len +
                     (uint32_t)(2U * MOEPCB_LINK_MAX_FRAME) + 16U;

    if (data == 0)
    {
        return;
    }
    while (pos < len && guard > 0U)
    {
        moepcb_link_frame_t frame;
        uint16_t consumed = 0U;
        int rc;
        uint16_t tail;

        guard--;
        rc = MoEPCB_LinkParserFeedConsumed(&g_parser, &data[pos],
                                           (uint16_t)(len - pos), &frame,
                                           &consumed);
        if (consumed == 0U && rc == 0)
        {
            break;
        }
        pos = (uint16_t)(pos + consumed);
        if (rc != 1)
        {
            continue;
        }
        if (g_rx_count >= MOEPCB_LINK_RX_QUEUE_DEPTH)
        {
            g_stats.rx_dropped++;
            continue;
        }
        tail = rx_tail();
        g_rx_queue[tail] = frame;
        g_rx_count++;
    }
}

static void dispatch_frame(const moepcb_link_frame_t *frame)
{
    g_stats.rx_frames++;
    if (is_response_type(frame->type))
    {
        if (g_pending_active && frame->seq == g_pending_seq)
        {
            /* Response types are pinned to the request that produced them:
             * PING -> PONG, COMMAND -> COMMAND_RESPONSE.  An ERROR or a
             * mismatched success reply does not complete the pending
             * request; it is counted as a stray response so the
             * stop-and-wait layer keeps retransmitting. */
            uint8_t expected = 0U;

            if (g_pending_type == MOEPCB_LINK_TYPE_PING)
            {
                expected = MOEPCB_LINK_TYPE_PONG;
            }
            else if (g_pending_type == MOEPCB_LINK_TYPE_COMMAND)
            {
                expected = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            }

            if (expected != 0U && frame->type == expected)
            {
                g_pending_active = 0U;
                /* Invalidate any queued retransmission bytes. */
                g_pending_generation++;
                g_stats.responses++;
                if (g_resp_handler != 0)
                {
                    g_resp_handler(frame->type, frame->seq, frame->payload,
                                   frame->payload_len);
                }
            }
            else
            {
                g_stats.duplicates++;
            }
        }
        else
        {
            /* Stray response: no outstanding request with this sequence. */
            g_stats.duplicates++;
        }
        return;
    }

    if (!is_known_type(frame->type))
    {
        /* Unknown type: error reply only, control code never runs. */
        g_stats.unknown_types++;
        send_status_reply(MOEPCB_LINK_ERROR_UNKNOWN_TYPE, frame->type,
                          frame->seq);
        return;
    }

    /* Known request/event: sequence window first. */
    {
        int verdict =
            MoEPCB_LinkAcceptSequence(&g_rx_seq, frame->seq, frame->flags);

        if (verdict == MOEPCB_LINK_SEQUENCE_STALE)
        {
            g_stats.duplicates++;
            return;
        }
        if (verdict == MOEPCB_LINK_SEQUENCE_DUPLICATE)
        {
            g_stats.duplicates++;
            if (frame->type == MOEPCB_LINK_TYPE_EVENT)
            {
                return;
            }
            if (is_idempotent(frame->type))
            {
                /* Idempotent: replay the cached response verbatim. */
                if (g_resp_cache_valid &&
                    g_resp_cache_seq == frame->seq &&
                    g_resp_cache_type == frame->type)
                {
                    (void)tx_enqueue_raw(g_resp_cache, g_resp_cache_len);
                }
            }
            else
            {
                /* Non-idempotent: duplicate status, handler runs once. */
                send_status_reply(MOEPCB_LINK_ERROR_DUPLICATE, frame->type,
                                  frame->seq);
            }
            return;
        }
    }

    /* NEW request/event: run the handler exactly once. */
    {
        uint8_t resp_type = 0U;
        uint8_t resp_payload[MOEPCB_LINK_MAX_PAYLOAD];
        uint16_t resp_len = (uint16_t)sizeof(resp_payload);
        int rc;

        if (g_cmd_handler == 0)
        {
            g_stats.unknown_types++;
            send_status_reply(MOEPCB_LINK_ERROR_UNKNOWN_TYPE, frame->type,
                              frame->seq);
            return;
        }
        rc = g_cmd_handler(frame->type, frame->payload, frame->payload_len,
                           &resp_type, resp_payload, &resp_len);
        if (rc == 0)
        {
            moepcb_link_frame_t resp;
            uint8_t encoded[MOEPCB_LINK_MAX_FRAME];
            uint16_t encoded_len = 0U;
            uint16_t i;
            uint8_t resp_flags =
                (uint8_t)(resp_type == MOEPCB_LINK_TYPE_ERROR
                              ? MOEPCB_LINK_FLAG_ERROR
                              : 0U);

            resp.version = MOEPCB_LINK_VERSION;
            resp.type = resp_type;
            resp.flags = resp_flags;
            resp.seq = frame->seq;
            resp.payload_len = resp_len;
            for (i = 0U; i < resp_len; i++)
            {
                resp.payload[i] = resp_payload[i];
            }
            if (MoEPCB_LinkEncode(&resp, encoded, sizeof(encoded),
                                  &encoded_len) == 0)
            {
                /* Cache idempotent replies regardless of the queue outcome:
                 * the template survives transient transport pressure, and
                 * duplicate requests replay it (each replay re-attempts the
                 * enqueue through tx_enqueue_raw).  The reset flag, when
                 * pending, is applied at actual enqueue time. */
                if (is_idempotent(frame->type))
                {
                    for (i = 0U; i < encoded_len; i++)
                    {
                        g_resp_cache[i] = encoded[i];
                    }
                    g_resp_cache_len = encoded_len;
                    g_resp_cache_valid = 1U;
                    g_resp_cache_seq = frame->seq;
                    g_resp_cache_type = frame->type;
                }
                (void)tx_enqueue_raw(encoded, encoded_len);
            }
        }
        else if (rc == 1)
        {
            /* Handled with no reply (EVENT path). */
            if (is_idempotent(frame->type))
            {
                g_resp_cache_valid = 0U;
            }
        }
        else
        {
            g_stats.unknown_types++;
            send_status_reply(MOEPCB_LINK_ERROR_UNKNOWN_TYPE, frame->type,
                              frame->seq);
        }
    }
}

static void handle_connection_edge(uint8_t now)
{
    if (g_connected && !now)
    {
        /* Link down: stale bytes must never leak into the next link. */
        g_tx_head = 0U;
        g_tx_count = 0U;
        g_rx_head = 0U;
        g_rx_count = 0U;
        MoEPCB_LinkParserInit(&g_parser);
        MoEPCB_LinkSequenceReset(&g_rx_seq);
        g_pending_active = 0U;
        g_resp_cache_valid = 0U;
        g_pending_generation++;
    }
    if (!g_connected && now)
    {
        /* First outgoing frame of the new generation is flagged. */
        g_need_reset = 1U;
        g_pending_generation++;
    }
    g_connected = now;
}

int MoEPCB_WirelessLinkInit(void)
{
    g_rx_head = 0U;
    g_rx_count = 0U;
    g_tx_head = 0U;
    g_tx_count = 0U;
    g_next_seq = 0U;
    g_need_reset = 0U;
    g_connected = 0U;
    g_ticks = 0U;
    g_time_ms = 0;
    g_resp_cache_len = 0U;
    g_resp_cache_valid = 0U;
    g_resp_cache_seq = 0U;
    g_resp_cache_type = 0U;
    g_pending_active = 0U;
    g_pending_seq = 0U;
    g_pending_type = 0U;
    g_pending_len = 0U;
    g_pending_deadline = 0U;
    g_pending_retries = 0U;
    g_pending_generation = 0U;
    g_stats.rx_frames = 0U;
    g_stats.rx_dropped = 0U;
    g_stats.tx_frames = 0U;
    g_stats.tx_dropped = 0U;
    g_stats.tx_retries = 0U;
    g_stats.tx_timeouts = 0U;
    g_stats.responses = 0U;
    g_stats.duplicates = 0U;
    g_stats.unknown_types = 0U;
    g_stats.parser_length_errors = 0U;
    g_stats.parser_version_errors = 0U;
    g_stats.parser_crc_errors = 0U;
    g_cmd_handler = default_command_handler;
    g_resp_handler = 0;
    MoEPCB_LinkParserInit(&g_parser);
    MoEPCB_LinkSequenceInit(&g_rx_seq);
    return 0;
}

void MoEPCB_WirelessLinkService(uint16_t budget)
{
    uint8_t now = link_connected();
    uint32_t stamp = link_now();
    uint16_t n;

    handle_connection_edge(now);
    g_ticks++;

    if (now && budget > 0U)
    {
        (void)MoEPCB_BleTransportDrainRx(link_rx_fragment, budget);
    }

    /* Dispatch at most budget queued frames. */
    n = 0U;
    while (n < budget && g_rx_count > 0U)
    {
        moepcb_link_frame_t frame = g_rx_queue[g_rx_head];

        g_rx_head = (uint16_t)((g_rx_head + 1U) % MOEPCB_LINK_RX_QUEUE_DEPTH);
        g_rx_count--;
        dispatch_frame(&frame);
        n++;
    }

    /* Stream the TX queue: only bytes that fit free transport slots. */
    if (now)
    {
        uint16_t tx_iter = 0U;

        while (tx_iter < budget && g_tx_count > 0U)
        {
            link_tx_entry_t *head = &g_tx_queue[g_tx_head];
            uint16_t pending = MoEPCB_BleTransportTxPendingCount();
            uint16_t cap = (uint16_t)MOEPCB_BLE_TRANSPORT_TX_QUEUE_DEPTH;
            uint16_t free =
                (uint16_t)(pending < cap ? cap - pending : (uint16_t)0);
            uint16_t allowance;
            uint16_t remaining;
            uint16_t take;
            int rc;

            if (head->is_retry && (!g_pending_active ||
                                   head->generation != g_pending_generation))
            {
                /* Retransmission bytes whose pending request has already been
                 * answered (or otherwise invalidated) must never go on the
                 * air: drop the queued entry without sending. */
                g_tx_head = (uint16_t)((g_tx_head + 1U) %
                                       MOEPCB_LINK_TX_QUEUE_DEPTH);
                g_tx_count--;
                tx_iter++;
                continue;
            }
            if (head->sent >= head->len)
            {
                g_tx_head = (uint16_t)((g_tx_head + 1U) %
                                       MOEPCB_LINK_TX_QUEUE_DEPTH);
                g_tx_count--;
                tx_iter++;
                continue;
            }
            allowance =
                (uint16_t)(free * MoEPCB_BleTransportPayloadLimit());
            if (allowance == 0U)
            {
                break;
            }
            remaining = (uint16_t)(head->len - head->sent);
            take = remaining < allowance ? remaining : allowance;
            rc = MoEPCB_BleTransportSend(&head->data[head->sent], take);
            if (rc != MOEPCB_BLE_TRANSPORT_OK)
            {
                break;
            }
            head->sent = (uint16_t)(head->sent + take);
            if (head->sent >= head->len)
            {
                g_tx_head = (uint16_t)((g_tx_head + 1U) %
                                       MOEPCB_LINK_TX_QUEUE_DEPTH);
                g_tx_count--;
                g_stats.tx_frames++;
            }
            tx_iter++;
        }
    }

    /* Pending-request timeout: same bytes, same sequence, bounded. */
    if (g_pending_active && now &&
        stamp >= g_pending_deadline)
    {
        if (g_pending_retries > 0U)
        {
            /* Retry count and the timeout deadline are consumed only when
             * the retransmission is actually queued; a full link TX queue
             * must not burn a retry or falsely advance the deadline. */
            int rc = tx_enqueue_raw_ex(g_pending_data, g_pending_len, 1U);

            if (rc == MOEPCB_WIRELESS_LINK_OK)
            {
                g_pending_retries--;
                g_stats.tx_retries++;
                g_pending_deadline = link_now() + link_timeout_span();
            }
            else
            {
                /* Enqueue blocked: try again on the next Service pass. */
                g_pending_deadline = link_now() + 1U;
            }
        }
        else
        {
            g_pending_active = 0U;
            g_pending_generation++;
            g_stats.tx_timeouts++;
        }
    }

    g_stats.parser_length_errors = g_parser.invalid_length_count;
    g_stats.parser_version_errors = g_parser.invalid_version_count;
    g_stats.parser_crc_errors = g_parser.crc_error_count;
}

int MoEPCB_WirelessLinkSend(uint8_t type, uint8_t flags,
                            const uint8_t *payload, uint16_t len,
                            uint8_t *seq_out)
{
    moepcb_link_frame_t frame;
    uint8_t encoded[MOEPCB_LINK_MAX_FRAME];
    uint16_t encoded_len = 0U;
    uint16_t i;
    int rc;

    if (len > MOEPCB_LINK_MAX_PAYLOAD ||
        (len > 0U && payload == 0))
    {
        return MOEPCB_WIRELESS_LINK_ERR_ARG;
    }
    if (!is_known_type(type))
    {
        return MOEPCB_WIRELESS_LINK_ERR_ARG;
    }
    handle_connection_edge(link_connected());
    if (!link_connected())
    {
        return MOEPCB_WIRELESS_LINK_BLOCKED;
    }
    if ((flags & MOEPCB_LINK_FLAG_RESPONSE_REQUESTED) != 0U &&
        is_request_type(type) && g_pending_active)
    {
        /* Stop-and-wait: one outstanding request; caller retries later. */
        return MOEPCB_WIRELESS_LINK_BUSY;
    }
    frame.version = MOEPCB_LINK_VERSION;
    frame.type = type;
    frame.flags = flags;
    /* The connection-reset bit is applied to the first actually queued
     * byte stream by tx_enqueue_raw, so it survives a blocked enqueue
     * and covers responses as well as Send calls. */
    frame.seq = g_next_seq;
    frame.payload_len = len;
    for (i = 0U; i < len; i++)
    {
        frame.payload[i] = payload[i];
    }
    if (MoEPCB_LinkEncode(&frame, encoded, sizeof(encoded), &encoded_len) != 0)
    {
        return MOEPCB_WIRELESS_LINK_ERR_ARG;
    }
    rc = tx_enqueue_raw(encoded, encoded_len);
    if (rc != MOEPCB_WIRELESS_LINK_OK)
    {
        return rc;
    }
    if ((flags & MOEPCB_LINK_FLAG_RESPONSE_REQUESTED) != 0U &&
        is_request_type(type))
    {
        g_pending_active = 1U;
        g_pending_generation++;
        g_pending_seq = g_next_seq;
        g_pending_type = type;
        for (i = 0U; i < encoded_len; i++)
        {
            g_pending_data[i] = encoded[i];
        }
        g_pending_len = encoded_len;
        g_pending_deadline = link_now() + link_timeout_span();
        g_pending_retries = (uint32_t)MOEPCB_LINK_MAX_RETRIES;
    }
    if (seq_out != 0)
    {
        *seq_out = g_next_seq;
    }
    g_next_seq++;
    return MOEPCB_WIRELESS_LINK_OK;
}

uint32_t MoEPCB_WirelessLinkStats(moepcb_link_stats_t *out)
{
    if (out == 0)
    {
        return 1U;
    }
    *out = g_stats;
    return 0U;
}

void MoEPCB_WirelessLinkSetTimeSource(moepcb_link_time_ms_t source)
{
    g_time_ms = source;
    g_ticks = 0U;
}

void MoEPCB_WirelessLinkSetCommandHandler(moepcb_link_command_handler_t h)
{
    g_cmd_handler = h;
}

void MoEPCB_WirelessLinkSetResponseHandler(moepcb_link_response_handler_t h)
{
    g_resp_handler = h;
}

void MoEPCB_WirelessLinkTestSimulateReconnect(void)
{
    /* Same reset the disconnect edge performs, plus the new-link flag. */
    g_tx_head = 0U;
    g_tx_count = 0U;
    g_rx_head = 0U;
    g_rx_count = 0U;
    MoEPCB_LinkParserInit(&g_parser);
    MoEPCB_LinkSequenceReset(&g_rx_seq);
    g_pending_active = 0U;
    g_resp_cache_valid = 0U;
    g_pending_generation++;
    g_need_reset = 1U;
}

/*
 * Diagnostic readout for the BLE link.  Indexes 0..11 are the fields of
 * moepcb_link_stats_t in declaration order; 12..16 are transport counters.
 * The CMSIS-DAP vendor command uses this so it does not need the struct
 * layout (DAP_vendor.c is shared by images without the link module).
 */
uint32_t MoEPCB_WirelessLinkDiag(uint8_t index)
{
    moepcb_link_stats_t st;
    uint32_t values[12];

    if (index < 12U)
    {
        if (MoEPCB_WirelessLinkStats(&st) != 0U)
        {
            return 0U;
        }
        values[0] = st.rx_frames;
        values[1] = st.rx_dropped;
        values[2] = st.tx_frames;
        values[3] = st.tx_dropped;
        values[4] = st.tx_retries;
        values[5] = st.tx_timeouts;
        values[6] = st.responses;
        values[7] = st.duplicates;
        values[8] = st.unknown_types;
        values[9] = st.parser_length_errors;
        values[10] = st.parser_version_errors;
        values[11] = st.parser_crc_errors;
        return values[index];
    }
    switch (index)
    {
        case 12U: return MoEPCB_BleTransportRxDroppedCount();
        case 13U: return MoEPCB_BleTransportTxDroppedCount();
        case 14U: return MoEPCB_BleTransportTxErrorCount();
        case 15U: return (uint32_t)MoEPCB_BleTransportConnected();
        case 16U: return (uint32_t)MoEPCB_BleTransportPayloadLimit();
        default:  return 0U;
    }
}
