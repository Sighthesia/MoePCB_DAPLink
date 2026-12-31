#include "moepcb_peer_link.h"

#include <stddef.h>

#include "led_animation.h"
#include "moepcb_ble_config.h"
#ifdef MOEPCB_BLE_CENTRAL_RUNTIME
#include "moepcb_ble_central.h"
#endif
#include "moepcb_ble_transport.h"
#include "moepcb_ble_wch.h"
#include "moepcb_wireless_link.h"
#include "touch_input.h"
#include "moepcb_control.h"
#ifdef MOEPCB_OTA_ENABLE
#include "moepcb_ota.h"
#endif
#include "panel_key.h"
#include "moepcb_partner.h"

/* Frame payloads.  Version 1 is the only one defined; a peer that sends a
 * newer version is ignored rather than guessed at. */
#define PEER_HELLO_VERSION   0x01U
#define PEER_HEARTBEAT_VERSION 0x01U
#define PEER_CMD_HELLO       0x01U
#define PEER_CMD_WINK        0x02U
#define PEER_CMD_HOST_LIGHTING 0x30U
#define PEER_CMD_SYNC_PROBE  0x10U
#define PEER_CMD_SYNC_SET    0x11U
#define PEER_SYNC_PROBE_RSP  0x12U
#define PEER_SYNC_SET_ACK    0x13U
#define PEER_EVENT_HEARTBEAT 0x01U
#define PEER_EVENT_ANGRY     0x02U
#define PEER_EVENT_CHARGE    0x03U
#define PEER_EVENT_RELEASE   0x04U
#define PEER_EVENT_STYLE     0x05U
#define PEER_STYLE_LEAD_FRAMES 10U
#define PEER_CHARGE_HOLD_MS  1000U
#define PEER_CHARGE_SEND_MS  250U
#define PEER_WINK_CAUSE_HEAD 0x01U
#define PEER_ANGRY_HOLD_MS   1000U
#define PEER_ANGRY_SEND_MS   500U

#define PEER_HELLO_MAX_TRIES 3U
#define PEER_HELLO_RETRY_MS  3000U
#define PEER_HEARTBEAT_MS    2000U
#define PEER_PEER_TIMEOUT_MS 8000U
#define PEER_WINK_RETRY_MS   500U
#define PEER_SYNC_RETRY_MS   2000U
#define PEER_SYNC_TIMEOUT_MS 1500U
#define PEER_SYNC_MAX_TRIES  3U
#define PEER_SYNC_LINK_DELAY_MAX_MS 250U
#define PEER_SYNC_FRAME_LEAD  20U
#define PEER_SYNC_SEED        0xA57BU
#define PEER_SYNC_FRAME_MS    10U

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
#define PEER_ROLE_ID 2U
#else
#define PEER_ROLE_ID 1U
#endif

enum {
    PEER_STATE_IDLE = 0,
    PEER_STATE_PROBING,
    PEER_STATE_ACTIVE,
};

enum {
    PEER_DIAG_STATE = 0,
    PEER_DIAG_READY,
    PEER_DIAG_HELLO_TX,
    PEER_DIAG_HELLO_RX,
    PEER_DIAG_HEARTBEAT_TX,
    PEER_DIAG_HEARTBEAT_RX,
    PEER_DIAG_WINK_TX,
    PEER_DIAG_WINK_RX,
    PEER_DIAG_PONG_RX,
    PEER_DIAG_BUSY,
    PEER_DIAG_READY_EDGES,
    PEER_DIAG_PEER_LOST,
    PEER_DIAG_PEER_SEEN,
    PEER_DIAG_LAST_HEARTBEAT_AGE,
    PEER_DIAG_WINK_ACK,
    PEER_DIAG_SYNC_STATE,
    PEER_DIAG_SYNC_OFFSET,
    PEER_DIAG_SYNC_DELAY,
    PEER_DIAG_SYNC_FRAME,
};

static volatile uint32_t g_diag[MOEPCB_PEER_LINK_DIAG_COUNT];
static uint8_t g_was_ready;
static uint8_t g_state;
static uint8_t g_peer_seen;
static uint8_t g_hello_pending;
static uint8_t g_hello_tries;
static uint8_t g_hello_flag;
static uint8_t g_hello_expected;
static uint8_t g_hello_seq;
static uint8_t g_wink_flag;
static uint8_t g_wink_requested;
static uint32_t g_remote_angry_until;
static uint32_t g_last_angry_tx_ms;
static uint8_t g_last_angry_sent;
static uint32_t g_remote_charge_until;
static uint32_t g_last_charge_tx_ms;
static uint8_t g_remote_charge_level;
static uint8_t g_last_charge_sent;
static uint8_t g_last_charge_release;
static uint8_t g_release_flag;
static uint8_t g_style_pending, g_style_pattern, g_style_brightness;
static uint32_t g_style_apply_frame;
static uint8_t g_style_rx_pattern, g_style_rx_brightness, g_style_rx_valid;
static uint32_t g_style_rx_frame;
static uint8_t g_style_tx_pending, g_style_tx_payload[6];
static uint8_t g_last_head;
static uint32_t g_hello_sent_ms;
static uint32_t g_last_heartbeat_tx_ms;
static uint32_t g_last_heartbeat_rx_ms;
static uint32_t g_last_wink_tx_ms;
static uint32_t g_last_wink_try_ms;
static uint8_t g_sync_state;
static uint8_t g_sync_seq;
static uint8_t g_sync_tries;
static uint8_t g_sync_pending_seq;
static uint8_t g_sync_waiting_probe;
static uint8_t g_sync_waiting_set;
static uint32_t g_sync_t0;
static uint32_t g_sync_t1;
static uint32_t g_sync_t2;
static uint32_t g_sync_sent_ms;
static uint32_t g_sync_last_probe_ms;
static uint32_t g_sync_apply_frame;
static int32_t g_sync_offset_ms;
static uint32_t g_sync_delay_ms;
static uint16_t g_sync_seed;

static uint32_t now_ms(void)
{
    return LED_Animation_SyncMillis();
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) |
           ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static void put_u32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8U);
    p[2] = (uint8_t)(value >> 16U);
    p[3] = (uint8_t)(value >> 24U);
}

static int32_t peer_sync_offset(void)
{
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    return 0;
#else
    return g_sync_offset_ms;
#endif
}

static uint32_t peer_shared_frame_now(void)
{
    return (LED_Animation_SyncMillis() + (uint32_t)peer_sync_offset()) /
           PEER_SYNC_FRAME_MS;
}

/*
 * A link is usable when frames can actually leave.  On the Peripheral side
 * that needs the peer's CCCD subscription, not merely a link: sending before
 * it is enabled is rejected by the notify backend, and the conversation would
 * open with lost frames.
 */
static uint8_t peer_ready(void)
{
#ifdef MOEPCB_NEARBY
    return 0; /* a NUS subscription is a host, never a board session */
#elif defined(MOEPCB_FIXED_PEER) && !defined(MOEPCB_BLE_CENTRAL_RUNTIME)
    if (!MoEPCB_PartnerConnected()) return 0;
#endif
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
    return MoEPCB_BleCentralConnected() ? 1U : 0U;
#else
    return (MoEPCB_BleTransportConnected() != 0U) &&
           (MoEPCB_BleWchTxSubscribed() != 0U);
#endif
}

static void peer_send_hello(uint32_t now)
{
    uint8_t payload[8];
    uint32_t uptime_s = now / 1000U;
    int rc;

    payload[0] = PEER_HELLO_VERSION;
    payload[1] = PEER_ROLE_ID;
    payload[2] = LED_Animation_Pattern();
    payload[3] = LED_Animation_Brightness();
    payload[4] = (uint8_t)(uptime_s & 0xFFU);
    payload[5] = (uint8_t)((uptime_s >> 8U) & 0xFFU);
    payload[6] = (uint8_t)((uptime_s >> 16U) & 0xFFU);
    payload[7] = (uint8_t)((uptime_s >> 24U) & 0xFFU);

    g_diag[PEER_DIAG_HELLO_TX]++;
    g_hello_sent_ms = now;
    g_hello_tries++;
    rc = MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_COMMAND,
                                 MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                 payload, sizeof(payload), &g_hello_seq);
    if (rc == MOEPCB_WIRELESS_LINK_OK)
    {
        g_hello_pending = 1U;
        g_hello_expected = 1U;
    }
    else
    {
        g_hello_pending = 0U;
        if (rc == MOEPCB_WIRELESS_LINK_BUSY)
        {
            g_diag[PEER_DIAG_BUSY]++;
        }
    }
}

#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
static int peer_send_sync_probe(uint32_t now)
{
    uint8_t payload[5];
    int rc;

    payload[0] = PEER_CMD_SYNC_PROBE;
    g_sync_t0 = LED_Animation_SyncMillis();
    put_u32(&payload[1], g_sync_t0);
    g_sync_sent_ms = now;
    g_sync_last_probe_ms = now;
    rc = MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_COMMAND,
                                 MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                 payload, sizeof(payload), &g_sync_seq);
    if (rc == MOEPCB_WIRELESS_LINK_OK)
    {
        g_sync_waiting_probe = 1U;
        g_sync_state = MOEPCB_PEER_SYNC_PROBING;
        g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
        return 0;
    }
    if (rc == MOEPCB_WIRELESS_LINK_BUSY)
    {
        g_diag[PEER_DIAG_BUSY]++;
    }
    return -1;
}
#endif

static int peer_send_sync_set(uint32_t now)
{
    uint8_t payload[13];
    int rc;
    uint32_t shared_future = LED_Animation_SyncMillis() +
                             (PEER_SYNC_FRAME_LEAD * PEER_SYNC_FRAME_MS);

    payload[0] = PEER_CMD_SYNC_SET;
    payload[1] = LED_Animation_Pattern();
    payload[2] = LED_Animation_Brightness();
    payload[3] = (uint8_t)g_sync_seed;
    payload[4] = (uint8_t)(g_sync_seed >> 8U);
    put_u32(&payload[5], shared_future / PEER_SYNC_FRAME_MS);
    put_u32(&payload[9], (uint32_t)g_sync_offset_ms);
    g_sync_apply_frame = shared_future / PEER_SYNC_FRAME_MS;
    g_sync_sent_ms = now;
    rc = MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_COMMAND,
                                 MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                 payload, sizeof(payload), &g_sync_pending_seq);
    if (rc == MOEPCB_WIRELESS_LINK_OK)
    {
        g_sync_waiting_set = 1U;
        g_sync_state = MOEPCB_PEER_SYNC_SETTING;
        g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
        return 0;
    }
    if (rc == MOEPCB_WIRELESS_LINK_BUSY)
    {
        g_diag[PEER_DIAG_BUSY]++;
    }
    return -1;
}

static void peer_send_heartbeat(uint32_t now)
{
    uint8_t payload[7];
    uint32_t uptime_s = now / 1000U;
    int rc;

    payload[0] = PEER_HEARTBEAT_VERSION;
    payload[1] = LED_Animation_Pattern();
    payload[2] = LED_Animation_Brightness();
    payload[3] = (uint8_t)(uptime_s & 0xFFU);
    payload[4] = (uint8_t)((uptime_s >> 8U) & 0xFFU);
    payload[5] = (uint8_t)((uptime_s >> 16U) & 0xFFU);
    payload[6] = (uint8_t)((uptime_s >> 24U) & 0xFFU);

    rc = MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U, payload,
                                 sizeof(payload), NULL);
    if (rc == MOEPCB_WIRELESS_LINK_OK)
    {
        g_diag[PEER_DIAG_HEARTBEAT_TX]++;
    }
    else if (rc == MOEPCB_WIRELESS_LINK_BUSY)
    {
        g_diag[PEER_DIAG_BUSY]++;
    }
}

static int peer_send_wink(uint32_t now)
{
    uint8_t payload[2];
    int rc;

    /* payload[0] is the command opcode, payload[1] the cause.  Sending only
     * the cause made the peer read it as HELLO (both started at 0x01), which
     * looked like a successful WINK response while the receiver never pulsed. */
    payload[0] = PEER_CMD_WINK;
    payload[1] = PEER_WINK_CAUSE_HEAD;
    g_last_wink_try_ms = now;
    rc = MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_COMMAND,
                                 MOEPCB_LINK_FLAG_RESPONSE_REQUESTED,
                                 payload, sizeof(payload), NULL);
    if (rc == MOEPCB_WIRELESS_LINK_OK)
    {
        g_diag[PEER_DIAG_WINK_TX]++;
        return 0;
    }
    if (rc == MOEPCB_WIRELESS_LINK_BUSY)
    {
        g_diag[PEER_DIAG_BUSY]++;
    }
    return -1;
}

static void peer_mark_active(uint32_t now)
{
    g_state = PEER_STATE_ACTIVE;
    g_peer_seen = 1U;
    g_last_heartbeat_rx_ms = now;
    g_hello_pending = 0U;
    g_hello_tries = 0U;
}

static int peer_command_handler(uint8_t type, const uint8_t *request,
                                uint16_t request_len, uint8_t *resp_type,
                                uint8_t *resp_payload, uint16_t *resp_len)
{
    uint32_t now = now_ms();

    if ((resp_type == NULL) || (resp_payload == NULL) || (resp_len == NULL))
    {
        return -1;
    }
#if defined(MOEPCB_NEARBY) || defined(MOEPCB_FIXED_PEER)
    if (!peer_ready() && type != MOEPCB_LINK_TYPE_PING &&
        !(type == MOEPCB_LINK_TYPE_COMMAND && request && request_len &&
          (request[0] == 0x31U || request[0] == PEER_CMD_HOST_LIGHTING
#ifdef MOEPCB_OTA_ENABLE
           || request[0] == 0x32U
#endif
          )))
        return -1;
#endif

    if (type == MOEPCB_LINK_TYPE_PING)
    {
        uint16_t i;
        if (request_len > *resp_len)
        {
            return -1;
        }
        for (i = 0U; i < request_len; i++)
        {
            resp_payload[i] = request[i];
        }
        *resp_type = MOEPCB_LINK_TYPE_PONG;
        *resp_len = request_len;
        return 0;
    }

    if (type == MOEPCB_LINK_TYPE_COMMAND)
    {
        if ((request == NULL) || (request_len < 1U))
        {
            return -1;
        }
        if (request[0] == PEER_CMD_HELLO)
        {
            /* Answer with our own identity, then treat the peer as live.  The
             * reply is the same shape as the request so either side can open
             * the conversation. */
            if (*resp_len < 8U)
            {
                return -1;
            }
            resp_payload[0] = PEER_HELLO_VERSION;
            resp_payload[1] = PEER_ROLE_ID;
            resp_payload[2] = LED_Animation_Pattern();
            resp_payload[3] = LED_Animation_Brightness();
            resp_payload[4] = (uint8_t)((now / 1000U) & 0xFFU);
            resp_payload[5] = (uint8_t)(((now / 1000U) >> 8U) & 0xFFU);
            resp_payload[6] = (uint8_t)(((now / 1000U) >> 16U) & 0xFFU);
            resp_payload[7] = (uint8_t)(((now / 1000U) >> 24U) & 0xFFU);
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 8U;
            g_diag[PEER_DIAG_HELLO_RX]++;
            g_hello_flag = 1U;
            peer_mark_active(now);
            return 0;
        }
        if (request[0] == PEER_CMD_SYNC_PROBE)
        {
            uint32_t receive_ms = LED_Animation_SyncMillis();
            uint32_t send_ms = LED_Animation_SyncMillis();
            uint8_t i;
            if ((request_len != 5U) || (*resp_len < 10U) ||
                (send_ms - receive_ms > 255U))
            {
                return -1;
            }
            resp_payload[0] = PEER_SYNC_PROBE_RSP;
            for (i = 0U; i < 4U; ++i) resp_payload[1U + i] = request[1U + i];
            put_u32(&resp_payload[5], receive_ms);
            /* MTU 23 leaves 20 bytes after ATT, 10 after link framing.
             * Encode t2 as elapsed processing time so the reply fits. */
            resp_payload[9] = (uint8_t)(send_ms - receive_ms);
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 10U;
            return 0;
        }
        if (request[0] == PEER_CMD_SYNC_SET)
        {
            uint8_t pattern;
            uint8_t level;
            uint16_t seed;
            uint32_t frame;
            int32_t offset;
            if ((request_len != 13U) || (*resp_len < 1U))
            {
                return -1;
            }
            pattern = request[1];
            level = request[2];
            seed = (uint16_t)request[3] | ((uint16_t)request[4] << 8U);
            frame = get_u32(&request[5]);
            offset = (int32_t)get_u32(&request[9]);
            if ((pattern >= LED_PATTERN_COUNT) || (level > 3U))
            {
                return -1;
            }
            g_sync_seed = seed;
            g_sync_offset_ms = offset;
            g_sync_apply_frame = frame;
            g_sync_state = MOEPCB_PEER_SYNC_SETTING;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
            LED_Animation_SyncSet(pattern, level, seed, offset, frame);
            resp_payload[0] = PEER_SYNC_SET_ACK;
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 1U;
            peer_mark_active(now);
            return 0;
        }
        if (request[0] == 0x31U && request_len == 1U && *resp_len >= 8U)
        {
            MoEPCB_IdentityReply(resp_payload);
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 8U;
            return 0;
        }
        if (request[0] == PEER_CMD_HOST_LIGHTING)
        {
            if (request_len != 5U || *resp_len < 4U || !MoEPCB_LightValid(request + 1))
                return -1;
            MoEPCB_LightReply(request + 1, Panel_Key_ConfirmLighting(), resp_payload);
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 4U;
            return 0;
        }
#ifdef MOEPCB_OTA_ENABLE
        if (request[0] == 0x32U)
        {
            uint16_t rsp_len;
            if (request_len < 2U || *resp_len < 3U)
            {
                return -1;
            }
            rsp_len = MoEPCB_OtaHandle(MoEPCB_OtaGlobal(),
                                       MOEPCB_OTA_BLE_MAX_CHUNK,
                                       request + 1,
                                       (uint16_t)(request_len - 1U),
                                       resp_payload,
                                       *resp_len);
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = rsp_len;
            return 0;
        }
#endif
        if (request[0] == PEER_CMD_WINK)
        {
            if (*resp_len < 1U)
            {
                return -1;
            }
            resp_payload[0] = 0U;
            *resp_type = MOEPCB_LINK_TYPE_COMMAND_RESPONSE;
            *resp_len = 1U;
            g_diag[PEER_DIAG_WINK_RX]++;
            g_wink_flag = 1U;
            peer_mark_active(now);
            return 0;
        }
        return -1;
    }

    if (type == MOEPCB_LINK_TYPE_EVENT)
    {
        if ((request == NULL) || (request_len < 1U))
        {
            return -1;
        }
        if (request[0] == PEER_EVENT_HEARTBEAT)
        {
            g_diag[PEER_DIAG_HEARTBEAT_RX]++;
            peer_mark_active(now);
            return 1;
        }
        if (request[0] == PEER_EVENT_ANGRY)
        {
            if (request_len >= 2U && request[1] == 0U)
            {
                g_remote_angry_until = 0U;
            }
            else
            {
                g_remote_angry_until = now + PEER_ANGRY_HOLD_MS;
            }
            peer_mark_active(now);
            return 1;
        }
        if (request[0] == PEER_EVENT_CHARGE)
        {
            if (request_len < 2U) return -1;
            g_remote_charge_until = now + PEER_CHARGE_HOLD_MS;
            g_remote_charge_level = request[1];
            return 1;
        }
        if (request[0] == PEER_EVENT_RELEASE)
        {
            g_remote_charge_until = 0U;
            g_remote_charge_level = 0U;
            g_release_flag = 1U;
            return 1;
        }
        if (request[0] == PEER_EVENT_STYLE)
        {
            uint8_t pattern;
            uint8_t level;
            uint32_t frame;
            if (request_len != 6U) return -1;
            pattern = request[1];
            level = request[2];
            frame = get_u32(&request[3]);
            if ((pattern >= LED_PATTERN_COUNT) || (level > 3U)) return -1;
            if (g_style_rx_valid && pattern == g_style_rx_pattern &&
                level == g_style_rx_brightness && frame == g_style_rx_frame)
                return 1;
            g_style_pending = 1U;
            g_style_pattern = pattern;
            g_style_brightness = level;
            g_style_apply_frame = frame;
            g_style_rx_pattern = pattern;
            g_style_rx_brightness = level;
            g_style_rx_frame = frame;
            g_style_rx_valid = 1U;
            return 1;
        }
        return -1;
    }

    return -1;
}

static void peer_response_handler(uint8_t type, uint8_t seq,
                                  const uint8_t *payload, uint16_t len)
{
    uint32_t now = now_ms();

    if (type == MOEPCB_LINK_TYPE_PONG)
    {
        g_diag[PEER_DIAG_PONG_RX]++;
        peer_mark_active(now_ms());
        return;
    }
    if (type != MOEPCB_LINK_TYPE_COMMAND_RESPONSE)
    {
        return;
    }
    if ((g_sync_waiting_probe != 0U) && (seq == g_sync_seq))
    {
        uint32_t t0;
        uint32_t t1;
        uint32_t t2;
        uint32_t t3 = LED_Animation_SyncMillis();
        int32_t estimate;
        int32_t one_way;
        uint32_t round_trip;
        if ((payload == NULL) || ((len != 10U) && (len != 13U)) ||
            (payload[0] != PEER_SYNC_PROBE_RSP) ||
            (get_u32(&payload[1]) != g_sync_t0))
        {
            g_sync_waiting_probe = 0U;
            g_sync_state = MOEPCB_PEER_SYNC_ERROR;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
            return;
        }
        t0 = get_u32(&payload[1]);
        t1 = get_u32(&payload[5]);
        t2 = (len == 10U) ? t1 + payload[9] : get_u32(&payload[9]);
        round_trip = t3 - t0;
        one_way = (int32_t)(t1 - t0) + (int32_t)(t2 - t3);
        estimate = one_way / 2;
        if ((round_trip > PEER_SYNC_LINK_DELAY_MAX_MS) ||
            ((uint32_t)(t2 - t1) > round_trip))
        {
            g_sync_waiting_probe = 0U;
            g_sync_state = MOEPCB_PEER_SYNC_ERROR;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
            return;
        }
        g_sync_waiting_probe = 0U;
        g_sync_tries = 0U;
        /* The probe measures (peripheral - central).  The peripheral maps its
         * local clock to the central's by adding the opposite value. */
        g_sync_offset_ms = -estimate;
        g_sync_delay_ms = round_trip - (t2 - t1);
        g_diag[PEER_DIAG_SYNC_OFFSET] = (uint32_t)g_sync_offset_ms;
        g_diag[PEER_DIAG_SYNC_DELAY] = g_sync_delay_ms;
        (void)peer_send_sync_set(now);
        return;
    }
    if ((g_sync_waiting_set != 0U) && (seq == g_sync_pending_seq))
    {
        if ((payload == NULL) || (len != 1U) ||
            (payload[0] != PEER_SYNC_SET_ACK))
        {
            g_sync_waiting_set = 0U;
            g_sync_state = MOEPCB_PEER_SYNC_ERROR;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
            return;
        }
        g_sync_waiting_set = 0U;
        /* The central's own clock is the master: its offset is zero.  The
         * value measured from the probe belongs to the peripheral. */
        LED_Animation_SyncSet(LED_Animation_Pattern(),
                              LED_Animation_Brightness(), g_sync_seed,
                              0, g_sync_apply_frame);
        g_sync_state = MOEPCB_PEER_SYNC_ACTIVE;
        g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
        g_diag[PEER_DIAG_SYNC_FRAME] = g_sync_apply_frame;
        peer_mark_active(now);
        return;
    }
    if ((g_hello_expected != 0U) && (seq == g_hello_seq))
    {
        g_hello_expected = 0U;
        g_hello_pending = 0U;
        if ((payload == NULL) || (len < 4U) ||
            (payload[0] != PEER_HELLO_VERSION))
        {
            return;
        }
        g_diag[PEER_DIAG_HELLO_RX]++;
        g_hello_flag = 1U;
        peer_mark_active(now_ms());
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
        g_sync_state = MOEPCB_PEER_SYNC_PROBING;
        g_sync_tries = 0U;
        g_sync_last_probe_ms = now_ms() - PEER_SYNC_RETRY_MS;
#endif
    }
    else
    {
        g_diag[PEER_DIAG_WINK_ACK]++;
        peer_mark_active(now_ms());
    }
}

void MoEPCB_PeerLinkInit(void)
{
    uint8_t index;

    for (index = 0U; index < MOEPCB_PEER_LINK_DIAG_COUNT; index++)
    {
        g_diag[index] = 0U;
    }
    g_was_ready = 0U;
    g_state = PEER_STATE_IDLE;
    g_peer_seen = 0U;
    g_hello_pending = 0U;
    g_hello_tries = 0U;
    g_hello_expected = 0U;
    g_hello_seq = 0U;
    g_hello_flag = 0U;
    g_wink_flag = 0U;
    g_wink_requested = 0U;
    g_remote_angry_until = 0U;
    g_last_angry_tx_ms = 0U;
    g_last_angry_sent = 0U;
    g_remote_charge_until = 0U;
    g_last_charge_tx_ms = 0U;
    g_remote_charge_level = 0U;
    g_last_charge_sent = 0U;
    g_last_charge_release = Touch_Input_ChargeReleaseSeq();
    g_release_flag = 0U;
    g_style_pending = 0U;
    g_style_tx_pending = 0U;
    g_style_rx_valid = 0U;
    g_last_head = 0U;
    g_hello_sent_ms = 0U;
    g_last_heartbeat_tx_ms = 0U;
    g_last_heartbeat_rx_ms = 0U;
    g_last_wink_tx_ms = 0U;
    g_last_wink_try_ms = 0U;
    g_sync_state = MOEPCB_PEER_SYNC_OFF;
    g_sync_seq = 0U;
    g_sync_tries = 0U;
    g_sync_pending_seq = 0U;
    g_sync_waiting_probe = 0U;
    g_sync_waiting_set = 0U;
    g_sync_t0 = g_sync_t1 = g_sync_t2 = 0U;
    g_sync_sent_ms = 0U;
    g_sync_last_probe_ms = 0U;
    g_sync_apply_frame = 0U;
    g_sync_offset_ms = 0;
    g_sync_delay_ms = 0U;
    g_sync_seed = PEER_SYNC_SEED;
    g_diag[PEER_DIAG_SYNC_STATE] = MOEPCB_PEER_SYNC_OFF;

    MoEPCB_WirelessLinkSetCommandHandler(peer_command_handler);
    MoEPCB_WirelessLinkSetResponseHandler(peer_response_handler);
}

void MoEPCB_PeerLinkService(void)
{
    uint32_t now = now_ms();
    uint8_t ready = peer_ready();

    g_diag[PEER_DIAG_READY] = ready;
    g_diag[PEER_DIAG_STATE] = g_state;

    if ((ready != 0U) && (g_was_ready == 0U))
    {
        g_diag[PEER_DIAG_READY_EDGES]++;
        g_state = PEER_STATE_PROBING;
        g_peer_seen = 0U;
        g_hello_pending = 0U;
        g_hello_expected = 0U;
        g_hello_tries = 0U;
        g_sync_state = PEER_ROLE_ID == 2U ? MOEPCB_PEER_SYNC_PROBING
                                         : MOEPCB_PEER_SYNC_OFF;
        g_sync_tries = 0U;
        g_sync_waiting_probe = 0U;
        g_sync_waiting_set = 0U;
        g_sync_last_probe_ms = now - PEER_SYNC_RETRY_MS;
        g_sync_seed = (uint16_t)(PEER_SYNC_SEED ^ (uint16_t)now);
        if (g_sync_seed == 0U) g_sync_seed = PEER_SYNC_SEED;
        g_hello_sent_ms = now;
        g_last_heartbeat_tx_ms = now;
        g_last_heartbeat_rx_ms = now;
        peer_send_hello(now);
        LED_Activity_Event();
    }
    else if ((ready == 0U) && (g_was_ready != 0U))
    {
        g_state = PEER_STATE_IDLE;
        g_peer_seen = 0U;
        g_hello_pending = 0U;
        g_hello_expected = 0U;
        g_wink_requested = 0U;
        g_last_head = 0U;
        g_sync_state = MOEPCB_PEER_SYNC_OFF;
        g_sync_waiting_probe = 0U;
        g_sync_waiting_set = 0U;
        g_remote_angry_until = 0U;
        g_last_angry_sent = 0U;
        g_remote_charge_until = 0U;
        g_release_flag = 0U;
        g_style_pending = 0U;
        g_style_tx_pending = 0U;
        g_style_rx_valid = 0U;
        LED_Animation_SyncClear();
        LED_Animation_SetRemoteAngry(0U);
        LED_Animation_SetRemoteCharge(0U);
    }
    g_was_ready = ready;

    if (ready == 0U)
    {
        g_diag[PEER_DIAG_STATE] = g_state;
        g_diag[PEER_DIAG_PEER_SEEN] = 0U;
        g_diag[PEER_DIAG_LAST_HEARTBEAT_AGE] = 0xFFFFFFFFUL;
        return;
    }

    /* HELLO: retry a bounded number of times, then stop addressing a peer
     * that never answers (a phone is the expected case). */
    if ((g_state == PEER_STATE_PROBING) && (g_hello_pending == 0U) &&
        (g_hello_tries < PEER_HELLO_MAX_TRIES) &&
        ((now - g_hello_sent_ms) >= PEER_HELLO_RETRY_MS))
    {
        peer_send_hello(now);
    }
    if ((g_state == PEER_STATE_PROBING) && (g_hello_pending != 0U) &&
        ((now - g_hello_sent_ms) >= PEER_HELLO_RETRY_MS))
    {
        g_hello_pending = 0U;
    }

    if (g_state == PEER_STATE_ACTIVE)
    {
        if (g_style_pending != 0U)
        {
            g_style_pending = 0U;
            LED_Animation_SyncSet(g_style_pattern, g_style_brightness,
                                  g_sync_seed, peer_sync_offset(),
                                  g_style_apply_frame);
            g_sync_apply_frame = g_style_apply_frame;
            g_sync_state = MOEPCB_PEER_SYNC_ACTIVE;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
            g_diag[PEER_DIAG_SYNC_FRAME] = g_sync_apply_frame;
        }
        if (g_style_tx_pending != 0U)
        {
            if (MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U,
                                        g_style_tx_payload,
                                        sizeof(g_style_tx_payload), NULL) ==
                MOEPCB_WIRELESS_LINK_OK)
                g_style_tx_pending = 0U;
        }
        /* Paired mode is the one place a local style change is shared: send
         * it to the peer and re-arm both sides on the same future frame. */
        if (!LED_Animation_SyncEngaged() && !LED_Animation_HostPreview() &&
            (g_sync_state == MOEPCB_PEER_SYNC_ACTIVE))
        {
            uint8_t pattern = LED_Animation_Pattern();
            uint8_t level = LED_Animation_Brightness();
            if ((pattern < LED_PATTERN_COUNT) && (level <= 3U))
            {
                uint32_t frame = peer_shared_frame_now() + PEER_STYLE_LEAD_FRAMES;
                g_style_tx_payload[0] = PEER_EVENT_STYLE;
                g_style_tx_payload[1] = pattern;
                g_style_tx_payload[2] = level;
                put_u32(&g_style_tx_payload[3], frame);
                g_style_tx_pending = 1U;
                LED_Animation_SyncSet(pattern, level, g_sync_seed,
                                      peer_sync_offset(), frame);
                g_sync_apply_frame = frame;
                g_sync_state = MOEPCB_PEER_SYNC_ACTIVE;
                g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
                g_diag[PEER_DIAG_SYNC_FRAME] = frame;
            }
        }
#if (MOEPCB_BLE_ROLE == MOEPCB_BLE_ROLE_CENTRAL)
        if ((g_sync_state != MOEPCB_PEER_SYNC_ACTIVE) &&
            (g_sync_waiting_probe == 0U) && (g_sync_waiting_set == 0U) &&
            (g_sync_tries < PEER_SYNC_MAX_TRIES) &&
            ((now - g_sync_last_probe_ms) >= PEER_SYNC_RETRY_MS))
        {
            g_sync_tries++;
            (void)peer_send_sync_probe(now);
        }
        if (((g_sync_waiting_probe != 0U) || (g_sync_waiting_set != 0U)) &&
            ((now - g_sync_sent_ms) >= PEER_SYNC_TIMEOUT_MS))
        {
            g_sync_waiting_probe = 0U;
            g_sync_waiting_set = 0U;
            g_sync_state = MOEPCB_PEER_SYNC_ERROR;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
        }
#else
        if ((g_sync_state == MOEPCB_PEER_SYNC_SETTING) &&
            LED_Animation_SyncActive() != 0U)
        {
            g_sync_state = MOEPCB_PEER_SYNC_ACTIVE;
            g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
        }
#endif
        if ((now - g_last_heartbeat_tx_ms) >= PEER_HEARTBEAT_MS)
        {
            peer_send_heartbeat(now);
            g_last_heartbeat_tx_ms = now;
        }
        if ((g_peer_seen != 0U) &&
            ((now - g_last_heartbeat_rx_ms) >= PEER_PEER_TIMEOUT_MS))
        {
            g_peer_seen = 0U;
            g_diag[PEER_DIAG_PEER_LOST]++;
        }

        /* Head touch is the human trigger for the peer's pulse.  Rising edge
         * only: the pad level stays true for the whole touch. */
        {
            uint8_t head = Touch_Input_Active(TOUCH_PAD_HEAD);
            if ((head != 0U) && (g_last_head == 0U) &&
                ((now - g_last_wink_tx_ms) >= PEER_WINK_RETRY_MS))
            {
                g_wink_requested = 1U;
            }
            g_last_head = head;
        }
        if ((g_wink_requested != 0U) &&
            ((now - g_last_wink_try_ms) >= PEER_WINK_RETRY_MS))
        {
            if (peer_send_wink(now) == 0)
            {
                g_wink_requested = 0U;
                g_last_wink_tx_ms = now;
            }
        }
        {
            uint8_t local_angry =
                (Touch_Input_Active(TOUCH_PAD_CHEST) != 0U &&
                 !Touch_Input_Locked()) ? 1U : 0U;
            if ((local_angry != g_last_angry_sent) ||
                (local_angry != 0U &&
                 ((now - g_last_angry_tx_ms) >= PEER_ANGRY_SEND_MS)))
            {
                uint8_t angry_payload[2] = { PEER_EVENT_ANGRY, local_angry };
                if (MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U,
                                            angry_payload, sizeof(angry_payload),
                                            NULL) == MOEPCB_WIRELESS_LINK_OK)
                {
                    g_last_angry_sent = local_angry;
                    g_last_angry_tx_ms = now;
                }
            }
        }
        {
            uint8_t charge = Touch_Input_ChargeLevel();
            uint8_t release_seq = Touch_Input_ChargeReleaseSeq();
            if (release_seq != g_last_charge_release)
            {
                uint8_t release_payload[2] = { PEER_EVENT_RELEASE, 0U };
                if (MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U,
                                            release_payload,
                                            sizeof(release_payload), NULL) ==
                    MOEPCB_WIRELESS_LINK_OK)
                {
                    g_last_charge_release = release_seq;
                    g_last_charge_sent = 0U;
                }
            }
            if (charge > 0U &&
                ((charge != g_last_charge_sent) ||
                 ((now - g_last_charge_tx_ms) >= PEER_CHARGE_SEND_MS)))
            {
                uint8_t charge_payload[2] = { PEER_EVENT_CHARGE, charge };
                if (MoEPCB_WirelessLinkSend(MOEPCB_LINK_TYPE_EVENT, 0U,
                                            charge_payload, sizeof(charge_payload),
                                            NULL) == MOEPCB_WIRELESS_LINK_OK)
                {
                    g_last_charge_sent = charge;
                    g_last_charge_tx_ms = now;
                }
            }
            else if (charge == 0U)
            {
                g_last_charge_sent = 0U;
            }
        }
    }

    if (g_hello_flag != 0U)
    {
        g_hello_flag = 0U;
        LED_Activity_Event();
    }
    if (g_wink_flag != 0U)
    {
        g_wink_flag = 0U;
        LED_Activity_Event();
    }
    if (g_remote_angry_until != 0U &&
        (int32_t)(now - g_remote_angry_until) >= 0)
        g_remote_angry_until = 0U;
    LED_Animation_SetRemoteAngry(g_remote_angry_until != 0U ? 1U : 0U);
    if (g_release_flag != 0U)
    {
        g_release_flag = 0U;
        LED_Activity_Event();
    }
    if (g_remote_charge_until != 0U &&
        (int32_t)(now - g_remote_charge_until) >= 0)
    {
        g_remote_charge_until = 0U;
        g_remote_charge_level = 0U;
    }
    LED_Animation_SetRemoteCharge(
        (g_remote_charge_until != 0U)
            ? (uint8_t)(((uint32_t)g_remote_charge_level * 39U) /
                        TOUCH_CHARGE_LEVELS)
            : 0U);

    g_diag[PEER_DIAG_STATE] = g_state;
    g_diag[PEER_DIAG_PEER_SEEN] = g_peer_seen;
    g_diag[PEER_DIAG_SYNC_STATE] = g_sync_state;
    g_diag[PEER_DIAG_SYNC_OFFSET] = (uint32_t)g_sync_offset_ms;
    g_diag[PEER_DIAG_SYNC_DELAY] = g_sync_delay_ms;
    g_diag[PEER_DIAG_SYNC_FRAME] = g_sync_apply_frame;
    g_diag[PEER_DIAG_LAST_HEARTBEAT_AGE] =
        (g_peer_seen != 0U) ? (now - g_last_heartbeat_rx_ms) : 0xFFFFFFFFUL;
}

void MoEPCB_PeerLinkRequestWink(void)
{
    g_wink_requested = 1U;
}

uint32_t MoEPCB_PeerLinkDiag(uint8_t index)
{
    return index < MOEPCB_PEER_LINK_DIAG_COUNT ? g_diag[index] : 0U;
}
