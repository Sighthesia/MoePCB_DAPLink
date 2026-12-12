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

/* Frame payloads.  Version 1 is the only one defined; a peer that sends a
 * newer version is ignored rather than guessed at. */
#define PEER_HELLO_VERSION   0x01U
#define PEER_HEARTBEAT_VERSION 0x01U
#define PEER_CMD_HELLO       0x01U
#define PEER_CMD_WINK        0x02U
#define PEER_EVENT_HEARTBEAT 0x01U
#define PEER_WINK_CAUSE_HEAD 0x01U

#define PEER_HELLO_MAX_TRIES 3U
#define PEER_HELLO_RETRY_MS  3000U
#define PEER_HEARTBEAT_MS    2000U
#define PEER_PEER_TIMEOUT_MS 8000U
#define PEER_WINK_RETRY_MS   500U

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
static uint8_t g_last_head;
static uint32_t g_hello_sent_ms;
static uint32_t g_last_heartbeat_tx_ms;
static uint32_t g_last_heartbeat_rx_ms;
static uint32_t g_last_wink_tx_ms;
static uint32_t g_last_wink_try_ms;

static uint32_t now_ms(void)
{
    return LED_Animation_Millis();
}

/*
 * A link is usable when frames can actually leave.  On the Peripheral side
 * that needs the peer's CCCD subscription, not merely a link: sending before
 * it is enabled is rejected by the notify backend, and the conversation would
 * open with lost frames.
 */
static uint8_t peer_ready(void)
{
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
        if ((request == NULL) || (request_len < 1U) ||
            (request[0] != PEER_EVENT_HEARTBEAT))
        {
            return -1;
        }
        g_diag[PEER_DIAG_HEARTBEAT_RX]++;
        peer_mark_active(now);
        return 1;
    }

    return -1;
}

static void peer_response_handler(uint8_t type, uint8_t seq,
                                  const uint8_t *payload, uint16_t len)
{
    (void)seq;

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
    g_last_head = 0U;
    g_hello_sent_ms = 0U;
    g_last_heartbeat_tx_ms = 0U;
    g_last_heartbeat_rx_ms = 0U;
    g_last_wink_tx_ms = 0U;
    g_last_wink_try_ms = 0U;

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

    g_diag[PEER_DIAG_STATE] = g_state;
    g_diag[PEER_DIAG_PEER_SEEN] = g_peer_seen;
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
