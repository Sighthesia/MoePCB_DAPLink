/* Host test for the board-to-board conversation layer.  The wireless link is
 * stubbed at its public API; the test drives the exact handler and service
 * code the firmware runs. */
#include <stdio.h>
#include <string.h>

#include "led_animation.h"
#include "moepcb_peer_link.h"
#include "moepcb_wireless_link.h"
#include "touch_input.h"
#include "moepcb_partner.h"
#ifdef MOEPCB_FIXED_PEER
static uint8_t known_peer;
uint8_t MoEPCB_PartnerConnected(void) { return known_peer; }
#endif

#define DIAG_STATE 0
#define DIAG_READY 1
#define DIAG_HELLO_TX 2
#define DIAG_HELLO_RX 3
#define DIAG_HEARTBEAT_TX 4
#define DIAG_HEARTBEAT_RX 5
#define DIAG_WINK_TX 6
#define DIAG_WINK_RX 7
#define DIAG_PONG_RX 8
#define DIAG_BUSY 9
#define DIAG_READY_EDGES 10
#define DIAG_PEER_LOST 11
#define DIAG_PEER_SEEN 12
#define DIAG_LAST_HEARTBEAT_AGE 13
#define DIAG_WINK_ACK 14

static int failures;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static uint32_t g_now = 1000U;
static int g_led_events;
static uint8_t g_head_active;
static uint8_t g_transport_connected = 1U;
static uint8_t g_tx_subscribed = 1U;
static uint8_t g_host_pattern = 3U;
static uint8_t g_host_brightness = 1U;
static int g_host_control_calls;

uint32_t LED_Animation_Millis(void)
{
    return g_now;
}

uint8_t LED_Animation_Pattern(void)
{
    return g_host_pattern;
}

uint8_t LED_Animation_Brightness(void)
{
    return g_host_brightness;
}

uint32_t LED_Animation_SyncMillis(void)
{
    return g_now;
}

void LED_Animation_SyncSet(uint8_t pattern, uint8_t brightness, uint16_t seed,
                           int32_t offset_ms, uint32_t shared_frame)
{
    (void)pattern;
    (void)brightness;
    (void)seed;
    (void)offset_ms;
    (void)shared_frame;
}

void LED_Animation_SyncClear(void)
{
}

int LED_Animation_HostControlSet(uint8_t pattern, uint8_t level)
{
    if (pattern >= LED_PATTERN_COUNT || level > 3U) return -1;
    g_host_pattern = pattern;
    g_host_brightness = level;
    g_host_control_calls++;
    return 0;
}

static uint8_t confirm;
uint8_t Panel_Key_ConfirmLighting(void) { return confirm; }
int MoEPCB_DeviceIdRead(uint8_t *id) { memset(id, 42, 6); return 0; }
uint8_t LED_Animation_DisplayPattern(void) { return g_host_pattern; }
uint8_t LED_Animation_DisplayBrightness(void) { return g_host_brightness; }
void LED_Animation_HostLocate(void) { }

uint8_t LED_Animation_SyncActive(void)
{
    return 0U;
}

uint8_t LED_Animation_SyncEngaged(void)
{
    return 1U;
}

uint8_t LED_Animation_HostPreview(void)
{
    return 0U;
}

uint32_t LED_Animation_SyncFrame(void)
{
    return g_now / 10U;
}

void LED_Activity_Event(void)
{
    g_led_events++;
}

void LED_Animation_SetRemoteAngry(uint8_t angry)
{
    (void)angry;
}

void LED_Animation_SetRemoteCharge(uint8_t gauge)
{
    (void)gauge;
}

uint8_t Touch_Input_Locked(void)
{
    return 0U;
}

uint8_t Touch_Input_ChargeLevel(void)
{
    return 0U;
}

uint8_t Touch_Input_ChargeReleaseSeq(void)
{
    return 0U;
}

uint8_t Touch_Input_Active(uint8_t pad)
{
    return pad == TOUCH_PAD_HEAD ? g_head_active : 0U;
}

uint8_t MoEPCB_BleTransportConnected(void)
{
    return g_transport_connected;
}

uint8_t MoEPCB_BleWchTxSubscribed(void)
{
    return g_tx_subscribed;
}

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint8_t seq;
    uint16_t len;
    uint8_t payload[MOEPCB_LINK_MAX_PAYLOAD];
} sent_frame_t;

static sent_frame_t g_sent[16];
static int g_sent_count;
static int g_send_result;
static uint8_t g_next_seq = 0x40U;
static moepcb_link_command_handler_t g_command;
static moepcb_link_response_handler_t g_response;

int MoEPCB_WirelessLinkSend(uint8_t type, uint8_t flags,
                            const uint8_t *payload, uint16_t len,
                            uint8_t *seq_out)
{
    sent_frame_t *frame;

    if (g_send_result != 0)
    {
        return g_send_result;
    }
    if (g_sent_count >= (int)(sizeof(g_sent) / sizeof(g_sent[0])))
    {
        return MOEPCB_WIRELESS_LINK_BUSY;
    }
    frame = &g_sent[g_sent_count++];
    frame->type = type;
    frame->flags = flags;
    frame->seq = g_next_seq++;
    frame->len = len;
    if ((payload != NULL) && (len > 0U))
    {
        memcpy(frame->payload, payload, len);
    }
    if (seq_out != NULL)
    {
        *seq_out = frame->seq;
    }
    return MOEPCB_WIRELESS_LINK_OK;
}

void MoEPCB_WirelessLinkSetCommandHandler(moepcb_link_command_handler_t h)
{
    g_command = h;
}

void MoEPCB_WirelessLinkSetResponseHandler(moepcb_link_response_handler_t h)
{
    g_response = h;
}

static int send_command(uint8_t type, const uint8_t *payload, uint16_t len,
                        uint8_t *resp_type, uint8_t *resp, uint16_t *resp_len)
{
    if (g_command == NULL)
    {
        return -1;
    }
    return g_command(type, payload, len, resp_type, resp, resp_len);
}

int main(void)
{
    uint8_t response[MOEPCB_LINK_MAX_PAYLOAD];
    uint16_t response_len;
    uint8_t response_type;
    uint8_t hello_seq;
    uint8_t ping[3] = { 0x11U, 0x22U, 0x33U };
    uint8_t hello[1] = { 0x01U };
    int hello_count;

    MoEPCB_PeerLinkInit();
    CHECK(g_command != NULL);
    CHECK(g_response != NULL);
    CHECK(g_sent_count == 0);

#if defined(MOEPCB_NEARBY) || defined(MOEPCB_FIXED_PEER)
    MoEPCB_PeerLinkService();
    CHECK(!g_sent_count && !g_led_events);
    response_len = sizeof(response);
    CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, hello, 1, &response_type, response, &response_len) < 0);
    uint8_t query_id = 0x31;
    CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, &query_id, 1, &response_type, response, &response_len) == 0);
    CHECK(response[0] == 0x64);
    uint8_t write_led[] = {0x30,1,1,1,0};
    CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, write_led, sizeof(write_led), &response_type, response, &response_len) == 0);
    CHECK(!response[1] && !g_host_control_calls);
#ifdef MOEPCB_NEARBY
    return failures != 0;
#else
    const uint8_t peer_addr[6] = {1,2,3,4,5,6}, other_addr[6] = {7,2,3,4,5,6};
    CHECK(!MoEPCB_PartnerMatches(0, other_addr));
    CHECK(!MoEPCB_PartnerMatches(1, peer_addr));
    known_peer = MoEPCB_PartnerMatches(0, peer_addr);
    CHECK(known_peer);
#endif
#endif
    /* A ready link opens the conversation with HELLO. */
    MoEPCB_PeerLinkService();
    CHECK(g_sent_count == 1);
    CHECK(g_sent[0].type == MOEPCB_LINK_TYPE_COMMAND);
    CHECK(g_sent[0].flags == MOEPCB_LINK_FLAG_RESPONSE_REQUESTED);
    CHECK(g_sent[0].payload[0] == 0x01U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_HELLO_TX) == 1U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_HELLO_RX) == 0U);
    hello_seq = g_sent[0].seq;

    /* The peer answers HELLO: ACTIVE and one visible event. */
    {
        uint8_t peer_hello[8] = { 0x01U, 0x02U, 3U, 1U, 0U, 0U, 0U, 0U };
        g_response(MOEPCB_LINK_TYPE_COMMAND_RESPONSE, hello_seq, peer_hello,
                   sizeof(peer_hello));
    }
    CHECK(MoEPCB_PeerLinkDiag(DIAG_HELLO_RX) == 1U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_STATE) == 1U); /* set by the next service */
    MoEPCB_PeerLinkService();
    CHECK(MoEPCB_PeerLinkDiag(DIAG_STATE) == 2U);
    CHECK(g_led_events == 2); /* link-up pulse + HELLO-reply pulse */

    /* Heartbeat every 2 s, one-way. */
    g_now += 2000U;
    MoEPCB_PeerLinkService();
    CHECK(g_sent_count == 2);
    CHECK(g_sent[1].type == MOEPCB_LINK_TYPE_EVENT);
    CHECK(g_sent[1].flags == 0U);
    CHECK(g_sent[1].payload[0] == 0x01U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_HEARTBEAT_TX) == 1U);

    /* Peer heartbeat keeps it alive. */
    {
        uint8_t heartbeat[7] = { 0x01U, 3U, 1U, 0U, 0U, 0U, 0U };
        uint16_t resp_len = 0U;
        int rc = send_command(MOEPCB_LINK_TYPE_EVENT, heartbeat,
                              sizeof(heartbeat), &response_type, response,
                              &resp_len);
        CHECK(rc == 1);
        CHECK(MoEPCB_PeerLinkDiag(DIAG_HEARTBEAT_RX) == 1U);
    }

    /* Head touch: one WINK per touch, not one per loop pass. */
    g_head_active = 1U;
    MoEPCB_PeerLinkService();
    CHECK(MoEPCB_PeerLinkDiag(DIAG_WINK_TX) == 1U);
    CHECK(g_sent[g_sent_count - 1].type == MOEPCB_LINK_TYPE_COMMAND);
    CHECK(g_sent[g_sent_count - 1].flags ==
          MOEPCB_LINK_FLAG_RESPONSE_REQUESTED);
    {
        int count = g_sent_count;
        MoEPCB_PeerLinkService();
        CHECK(g_sent_count == count);
    }
    g_head_active = 0U;
    MoEPCB_PeerLinkService();

    /* PING must still echo: the debug tooling depends on it. */
    response_len = sizeof(response);
    CHECK(send_command(MOEPCB_LINK_TYPE_PING, ping, sizeof(ping),
                       &response_type, response, &response_len) == 0);
    CHECK(response_type == MOEPCB_LINK_TYPE_PONG);
    CHECK(response_len == sizeof(ping));
    CHECK(memcmp(response, ping, sizeof(ping)) == 0);

    /* A peer-initiated HELLO is answered with our identity. */
    response_len = sizeof(response);
    CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, hello, sizeof(hello),
                       &response_type, response, &response_len) == 0);
    CHECK(response_type == MOEPCB_LINK_TYPE_COMMAND_RESPONSE);
    CHECK(response_len == 8U);
    CHECK(response[0] == 0x01U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_HELLO_RX) == 2U);
    MoEPCB_PeerLinkService(); /* consume the peer-HELLO pulse */

    /* A peer WINK is acknowledged and pulses the strip once. */
    {
        uint8_t wink[1] = { 0x02U };
        int before = g_led_events;
        response_len = sizeof(response);
        CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, wink, sizeof(wink),
                           &response_type, response, &response_len) == 0);
        CHECK(response_len == 1U);
        CHECK(MoEPCB_PeerLinkDiag(DIAG_WINK_RX) == 1U);
        MoEPCB_PeerLinkService();
        CHECK(g_led_events == before + 1);
    }

    /* Host lighting command is versioned, bounded, and returns applied state. */
    {
        uint8_t host_led[5] = { 0x30U, 1U, 4U, 2U, 1U };
        uint8_t query = 0x31U;
        response_len = sizeof(response);
        CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, &query, 1, &response_type, response, &response_len) == 0);
        CHECK(response_len == 8 && response[0] == 0x64 && response[7] == 42);
        CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, host_led, 5, &response_type, response, &response_len) == 0);
        CHECK(response[1] == 0 && g_host_control_calls == 0);
        confirm = 1;
        response_len = sizeof(response);
        CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, host_led, sizeof(host_led),
                           &response_type, response, &response_len) == 0);
        CHECK(response_type == MOEPCB_LINK_TYPE_COMMAND_RESPONSE);
        CHECK(response_len == 4U && response[0] == 0x65U && response[1] == 1U);
        CHECK(response[2] == 4U && response[3] == 2U);
        CHECK(g_host_pattern == 4U && g_host_brightness == 2U);
        CHECK(g_host_control_calls == 1);
        host_led[2] = 7U;
        CHECK(send_command(MOEPCB_LINK_TYPE_COMMAND, host_led, sizeof(host_led),
                           &response_type, response, &response_len) < 0);
        CHECK(g_host_control_calls == 1);
    }

    /* Silence for longer than the timeout marks the peer absent. */
    g_now += 9000U;
    MoEPCB_PeerLinkService();
    CHECK(MoEPCB_PeerLinkDiag(DIAG_PEER_SEEN) == 0U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_PEER_LOST) == 1U);
    CHECK(MoEPCB_PeerLinkDiag(DIAG_LAST_HEARTBEAT_AGE) == 0xFFFFFFFFUL);

    /* A link without a MoEPCB peer (a phone) must not be spammed forever:
     * at most three HELLO attempts, then quiet. */
    g_transport_connected = 0U;
    MoEPCB_PeerLinkService();
    g_transport_connected = 1U;
    g_tx_subscribed = 1U;
    hello_count = 0;
    {
        int i;
        for (i = 0; i < 10; i++)
        {
            g_now += 3100U;
            MoEPCB_PeerLinkService();
        }
    }
    {
        int i;
        for (i = 0; i < g_sent_count; i++)
        {
            if ((g_sent[i].type == MOEPCB_LINK_TYPE_COMMAND) &&
                (g_sent[i].len == 8U) &&
                (g_sent[i].payload[0] == 0x01U) &&
                (g_sent[i].flags == MOEPCB_LINK_FLAG_RESPONSE_REQUESTED))
            {
                hello_count++;
            }
        }
    }
    CHECK(hello_count == 4); /* the first conversation's HELLO + 3 attempts */

    if (failures == 0)
    {
        printf("test_moepcb_peer_link: PASS\n");
        return 0;
    }
    printf("test_moepcb_peer_link: %d failure(s)\n", failures);
    return 1;
}
