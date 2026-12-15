/* Two-board discovery. No GATT writes or connections. NUS remains available
 * for a computer. Manufacturer ID FFFF is for this bench protocol only. */
#include "moepcb_nearby.h"
#include "led_animation.h"
#include "touch_input.h"

nearby_t nearby;
static struct {
    uint8_t addr[6], flags, valid;
    uint32_t stamp, rx;
} inbox;
static struct {
    uint8_t flags, charge, wink_seq, release_seq, valid;
    uint32_t rx;
} rsp_inbox;

#define NEARBY_ANGRY_HOLD_MS 1000U
#define NEARBY_RSP_MARKER    0xD2U

static int compare(const uint8_t *a, const uint8_t *b)
{
    for (unsigned i = 0; i < 6; ++i)
        if (a[i] != b[i]) return (int)a[i] - b[i];
    return 0;
}

static int valid(const uint8_t *addr)
{
    static const uint8_t zero[6], erased[6] = {255,255,255,255,255,255};
    return compare(addr, zero) && compare(addr, erased);
}

void Nearby_Init(const uint8_t *mac, const uint8_t *adv)
{
    nearby = (nearby_t){0};
    inbox.valid = 0;
    rsp_inbox.valid = 0;
    for (unsigned i = 0; i < 6; ++i) nearby.self[i] = mac[i];
    for (unsigned i = 0; i < 21; ++i) nearby.prefix[i] = adv[i];
}

void Nearby_Encode(uint8_t *adv, uint32_t now)
{
    for (unsigned i = 0; i < 21; ++i) adv[i] = nearby.prefix[i];
    adv[21] = 9;
    adv[22] = adv[23] = adv[24] = 0xff;
    adv[25] = 0xd1; /* discovery v1 */
    adv[26] = nearby.role == NEAR_MASTER ?
        (uint8_t)(0x80 | nearby.style | (nearby.session << 5)) : 0;
    uint32_t stamp = now - nearby.origin;
    for (unsigned i = 0; i < 4; ++i) adv[27+i] = (uint8_t)(stamp >> (8*i));
}

/* TMOS owns both pointers. Only copy an exact project advertisement. */
void Nearby_Report(const uint8_t *mac, const uint8_t *adv, uint8_t len, uint32_t now)
{
    if (!mac || !adv || len < 31 || !valid(mac) || !valid(nearby.self) ||
        !compare(mac, nearby.self) || (nearby.seen && compare(mac, nearby.peer))) return;
    for (unsigned i = 0; i < 21; ++i)
        if (adv[i] != nearby.prefix[i]) return;
    if (adv[21] != 9 || adv[22] != 255 || adv[23] != 255 ||
        adv[24] != 255 || adv[25] != 0xd1) return;
    uint8_t flags = adv[26];
    if (flags && (!(flags & 128) || (flags & 7) >= LED_PATTERN_COUNT)) return;
    if ((flags & 128) && compare(mac, nearby.self) > 0) return;
    for (unsigned i = 0; i < 6; ++i) inbox.addr[i] = mac[i];
    inbox.flags = flags;
    inbox.rx = now;
    inbox.stamp = 0;
    for (unsigned i = 0; i < 4; ++i) inbox.stamp |= (uint32_t)adv[27+i] << (8*i);
    inbox.valid = 1;
}

void Nearby_BuildRspTail(uint8_t out[10])
{
    out[0] = 9U;
    out[1] = 0xFFU;
    out[2] = 0xFFU;
    out[3] = 0xFFU;
    out[4] = NEARBY_RSP_MARKER;
    out[5] = nearby.rsp_flags;
    out[6] = nearby.rsp_charge;
    out[7] = nearby.rsp_wink_seq;
    out[8] = nearby.rsp_release_seq;
    out[9] = 0U;
}

/* A SCAN_RSP arrives only in response to our active scan; it carries our
 * interaction tail after the complete device name. Copy what matters and let
 * Nearby_Service apply it (TMOS callback stays effect-free). */
void Nearby_RspReport(const uint8_t *mac, const uint8_t *adv, uint8_t len,
                      uint32_t now)
{
    unsigned pos = 0U;

    if (!mac || !adv || len < 30U || !valid(mac) || !valid(nearby.self) ||
        !compare(mac, nearby.self))
        return;
    if (nearby.seen) {
        if (compare(mac, nearby.peer)) return;
    } else if (inbox.valid) {
        if (compare(mac, inbox.addr)) return;
    } else {
        return;
    }
    while (pos + 1U < len) {
        uint8_t ad_len = adv[pos];
        if ((unsigned)ad_len + 1U > (unsigned)len - pos) return;
        if (ad_len >= 8U && adv[pos + 1U] == 0xFFU &&
            adv[pos + 2U] == 0xFFU && adv[pos + 3U] == 0xFFU &&
            adv[pos + 4U] == NEARBY_RSP_MARKER) {
            rsp_inbox.flags = adv[pos + 5U];
            rsp_inbox.charge = adv[pos + 6U];
            rsp_inbox.wink_seq = adv[pos + 7U];
            rsp_inbox.release_seq = adv[pos + 8U];
            rsp_inbox.rx = now;
            rsp_inbox.valid = 1U;
            return;
        }
        pos += (unsigned)ad_len + 1U;
    }
}

static void leave(void)
{
    if (nearby.role == NEAR_MASTER || nearby.role == NEAR_FOLLOW)
        LED_Animation_SyncClear();
    nearby.role = NEAR_IDLE;
    nearby.seen = 0;
    nearby.style = 0;
    nearby.origin = 0;
    nearby.angry_until = 0;
    nearby.remote_charge_until = 0;
    nearby.rsp_baseline = 0;
    rsp_inbox.valid = 0;
    LED_Animation_SetRemoteAngry(0);
    LED_Animation_SetRemoteCharge(0);
}

static void resume_shared(uint32_t now)
{
    uint32_t frame = (now - nearby.origin) / 10U;
    LED_Animation_SyncSet(nearby.style & 7U, nearby.style >> 3U, 0xa57b,
                          (int32_t)(0U - nearby.origin), frame);
}

static void start(uint8_t role, uint8_t style, uint32_t origin, uint32_t now)
{
    nearby.role = role;
    nearby.style = style;
    nearby.origin = origin;
    nearby.window = now;
    nearby.best = INT32_MIN;
    /* Bound replay on late joins. Normally the two radios see each other
     * within one scan and both replay from frame zero. */
    uint32_t frame = (now - origin) / 10U;
    LED_Animation_SyncSet(style & 7, style >> 3, 0xa57b,
                          (int32_t)(0U - origin), frame > 400 ? frame - 400 : 0);
}

void Nearby_Service(uint32_t now, uint8_t enabled)
{
    if (!enabled) {
        inbox.valid = 0;
        leave();
        return;
    }
    if (nearby.seen && now - nearby.last_seen >= 4000) leave();
    /* Local interaction sources are sampled here, not in a BLE callback. */
    {
        uint8_t locked = Touch_Input_Locked();
        uint8_t chest = (!locked && Touch_Input_Active(TOUCH_PAD_CHEST)) ? 1U : 0U;
        uint8_t head = (!locked && Touch_Input_Active(TOUCH_PAD_HEAD)) ? 1U : 0U;
        if (head && !nearby.last_head) {
            nearby.rsp_wink_seq++;
            nearby.rsp_dirty = 1U;
        }
        nearby.last_head = head;
        if (chest != nearby.rsp_flags) {
            nearby.rsp_flags = chest;
            nearby.rsp_dirty = 1U;
        }
        {
            uint8_t charge = Touch_Input_ChargeLevel();
            uint8_t release_seq = Touch_Input_ChargeReleaseSeq();
            if (charge != nearby.rsp_charge) {
                nearby.rsp_charge = charge;
                nearby.rsp_dirty = 1U;
            }
            if (release_seq != nearby.rsp_release_seq) {
                nearby.rsp_release_seq = release_seq;
                nearby.rsp_dirty = 1U;
            }
        }
    }
    /* The encounter's clock master keeps rendering its own current style as
     * the shared style. A local change on the master is local: it updates the
     * broadcast style (and session), while the follower only joins when its
     * own local style matches that style. */
    if (nearby.role == NEAR_MASTER && !LED_Animation_HostPreview() &&
        !LED_Animation_SyncEngaged()) {
        uint8_t local_style = LED_Animation_Pattern() |
                              (uint8_t)(LED_Animation_Brightness() << 3);
        if (local_style != nearby.style) {
            nearby.style = local_style;
            nearby.session = (uint8_t)((nearby.session + 1U) & 3U);
        }
        resume_shared(now);
    }
    if (rsp_inbox.valid) {
        rsp_inbox.valid = 0;
        if (nearby.rsp_baseline == 0U) {
            nearby.rsp_baseline = 1U;
            nearby.last_rsp_seq = rsp_inbox.wink_seq;
            nearby.last_rsp_release_seq = rsp_inbox.release_seq;
        }
        if (rsp_inbox.flags & 1U)
            nearby.angry_until = now + NEARBY_ANGRY_HOLD_MS;
        else
            nearby.angry_until = 0U;
        if (rsp_inbox.wink_seq != nearby.last_rsp_seq) {
            nearby.last_rsp_seq = rsp_inbox.wink_seq;
            LED_Activity_Event();
        }
        if (rsp_inbox.release_seq != nearby.last_rsp_release_seq) {
            nearby.last_rsp_release_seq = rsp_inbox.release_seq;
            nearby.remote_charge_until = 0;
            LED_Animation_SetRemoteCharge(0);
            LED_Activity_Event();
        } else if (rsp_inbox.charge > 0U) {
            nearby.remote_charge_until = now + 1000U;
            LED_Animation_SetRemoteCharge(
                (uint8_t)(((uint32_t)rsp_inbox.charge * 39U) /
                          TOUCH_CHARGE_LEVELS));
        } else {
            nearby.remote_charge_until = 0;
            LED_Animation_SetRemoteCharge(0);
        }
    }
    if (nearby.angry_until != 0U &&
        (int32_t)(now - nearby.angry_until) >= 0)
        nearby.angry_until = 0U;
    LED_Animation_SetRemoteAngry(nearby.angry_until != 0U ? 1U : 0U);
    if (nearby.remote_charge_until != 0U &&
        (int32_t)(now - nearby.remote_charge_until) >= 0) {
        nearby.remote_charge_until = 0;
        LED_Animation_SetRemoteCharge(0);
    }
    if (!inbox.valid) return;
    inbox.valid = 0;
    if (nearby.seen && inbox.stamp == nearby.last_tick && inbox.flags == nearby.last_flags) return;
    nearby.last_flags = inbox.flags;
    nearby.last_tick = inbox.stamp;
    nearby.reports++;
    nearby.last_seen = inbox.rx;
    nearby.seen = 1;
    for (unsigned i = 0; i < 6; ++i) nearby.peer[i] = inbox.addr[i];
    if (LED_Animation_HostPreview()) return;
    if (compare(nearby.self, nearby.peer) < 0) {
        if (nearby.role == NEAR_IDLE) {
            nearby.session = (nearby.session + 1) & 3;
            start(NEAR_MASTER, LED_Animation_Pattern() | (LED_Animation_Brightness() << 3), now, now);
        }
        return;
    }
    if (!(inbox.flags & 128)) {
        if (nearby.role == NEAR_FOLLOW) leave();
        return;
    }
    uint8_t session = (inbox.flags >> 5) & 3;
    uint8_t style = inbox.flags & 31;
    uint32_t origin = inbox.rx - inbox.stamp;
    {
        uint8_t local_style = LED_Animation_Pattern() |
                              (uint8_t)(LED_Animation_Brightness() << 3);
        if (local_style != style) {
            /* Discovery never changes the peer's style: when the local style
             * differs from the master's, stay on the local look and wait for
             * both sides to match again before resuming shared frames. */
            if (LED_Animation_SyncEngaged())
                LED_Animation_SyncClear();
            nearby.role = NEAR_FOLLOW;
            nearby.session = session;
            nearby.style = style;
            nearby.origin = origin;
            nearby.window = now;
            nearby.best = INT32_MIN;
            return;
        }
    }
    if (nearby.role != NEAR_FOLLOW || session != nearby.session ||
        style != nearby.style || !LED_Animation_SyncEngaged()) {
        nearby.session = session;
        start(NEAR_FOLLOW, style, origin, now);
        return;
    }
    /* A stamp precedes radio transmission. Pick the freshest observation
     * per window and slew, never reset the animation for ordinary reports. */
    int32_t correction = (int32_t)(nearby.origin - origin);
    if (correction > 250 || correction < -250) return;
    if (correction > nearby.best) nearby.best = correction;
    if (now - nearby.window >= 1000) {
        if (nearby.best != INT32_MIN) {
            int32_t step = nearby.best;
            if (step > 5) step = 5;
            if (step < -1) step = -1;
            nearby.origin -= (uint32_t)step;
            LED_Animation_SyncAdjust((int32_t)(0U - nearby.origin));
        }
        nearby.best = INT32_MIN;
        nearby.window = now;
    }
}
