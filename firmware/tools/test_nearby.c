#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "led_animation.h"
#include "moepcb_nearby.h"
#include "touch_input.h"

static unsigned starts, clears, adjusts, activity_events;
static int32_t offset;
static uint8_t active, preview, remote_angry, remote_charge;
static uint8_t test_chest, test_head, test_locked, test_charge, test_release;
static uint8_t test_pattern = 6U, test_brightness = 2U;

uint8_t LED_Animation_SyncEngaged(void) { return active; }
uint8_t LED_Animation_HostPreview(void) { return preview; }
uint8_t LED_Animation_Pattern(void) { return test_pattern; }
uint8_t LED_Animation_Brightness(void) { return test_brightness; }
void LED_Animation_SyncSet(uint8_t p, uint8_t b, uint16_t seed, int32_t dt, uint32_t frame)
{
    assert(p == 6 && b == 2 && seed == 0xa57b);
    (void)frame;
    starts++;
    active = 1;
    offset = dt;
}
void LED_Animation_SyncClear(void) { clears++; active = 0; }
void LED_Animation_SyncAdjust(int32_t dt) { offset = dt; adjusts++; }
void LED_Animation_SetRemoteAngry(uint8_t angry) { remote_angry = angry ? 1U : 0U; }
void LED_Animation_SetRemoteCharge(uint8_t gauge) { remote_charge = gauge; }
void LED_Activity_Event(void) { activity_events++; }
uint8_t Touch_Input_Active(uint8_t pad)
{
    return pad == TOUCH_PAD_CHEST ? test_chest :
           pad == TOUCH_PAD_HEAD ? test_head : 0U;
}
uint8_t Touch_Input_Locked(void) { return test_locked; }
uint8_t Touch_Input_ChargeLevel(void) { return test_charge; }
uint8_t Touch_Input_ChargeReleaseSeq(void) { return test_release; }

int main(void)
{
    const uint8_t low[6] = {1,2,3,4,5,6}, high[6] = {2,2,3,4,5,6};
    const uint8_t other[6] = {3,2,3,4,5,6};
    uint8_t adv[31] = {2,1,6,17,7}, idle[31], packet[31];

    Nearby_Init(high, adv);
    Nearby_Encode(idle, 77);
    Nearby_Init(low, adv);
    for (unsigned i = 0; i < 31; i++) Nearby_Report(high, idle, i, 100);
    Nearby_Report(low, idle, 31, 100);
    Nearby_Service(100, 1);
    assert(!nearby.seen && !starts);
    Nearby_Report(high, idle, 31, 100);
    assert(!starts); /* callback never renders */
    Nearby_Service(100, 1);
    assert(nearby.role == NEAR_MASTER && offset == -100 && starts == 1);
    Nearby_Encode(packet, 210);
    assert(packet[27] == 110);
    Nearby_Report(other, idle, 31, 200);
    Nearby_Service(200, 1);
    assert(nearby.reports == 1);
    Nearby_Service(210, 0);
    assert(clears == 1 && !nearby.seen);

    Nearby_Init(high, adv);
    packet[25] ^= 1;
    Nearby_Report(low, packet, 31, 300);
    packet[25] ^= 1;
    packet[26] |= 1; /* pattern 7 */
    Nearby_Report(low, packet, 31, 300);
    packet[26] ^= 1;
    Nearby_Service(300, 1);
    assert(!nearby.seen);
    Nearby_Report(low, packet, 31, 310);
    Nearby_Service(312, 1);
    assert(nearby.role == NEAR_FOLLOW && starts == 2 && offset == -200);
    packet[27] = 1114 & 255;
    packet[28] = 1114 >> 8;
    Nearby_Report(low, packet, 31, 1310);
    Nearby_Service(1312, 1);
    assert(adjusts == 1 && offset == -196 && starts == 2);
    Nearby_Report(low, packet, 31, 5309);
    Nearby_Service(5309, 1);
    assert(nearby.seen);
    Nearby_Service(5310, 1);
    assert(nearby.role == NEAR_IDLE && clears == 2);
    preview = 1;
    Nearby_Report(low, packet, 31, 6000);
    Nearby_Service(6000, 1);
    assert(!active);
    preview = 0;
    packet[27]++;
    Nearby_Report(low, packet, 31, 6001);
    Nearby_Service(6001, 1);
    assert(active);
    /* A different local style detaches the follower: the local look stays,
     * the master's shared style is unchanged, and matching again resumes sync. */
    active = 0;
    test_pattern = 1U;
    test_brightness = 0U;
    packet[27]++;
    Nearby_Report(low, packet, 31, 6002);
    Nearby_Service(6002, 1);
    assert(nearby.role == NEAR_FOLLOW && nearby.seen && !active &&
           nearby.style == (6U | (2U << 3)));
    packet[27]++;
    Nearby_Report(low, packet, 31, 6010);
    Nearby_Service(6010, 1);
    assert(nearby.role == NEAR_FOLLOW && nearby.seen && !active);
    test_pattern = 6U;
    test_brightness = 2U;
    packet[27]++;
    Nearby_Report(low, packet, 31, 6020);
    Nearby_Service(6020, 1);
    assert(nearby.role == NEAR_FOLLOW && active && starts == 4);

    /* Scan-response interactions: remote ANGRY clears on explicit release and
     * has a one-second dropout timeout, WINK pulses once, charge/release work. */
    active = 0;
    Nearby_Init(high, adv);
    Nearby_Report(low, packet, 31, 20000);
    Nearby_Service(20000, 1);
    assert(nearby.role == NEAR_FOLLOW && active);
    {
        uint8_t rsp[31] = {0};
        uint8_t tail[10];
        rsp[0] = 20U;
        rsp[1] = 0x09U;
        Nearby_BuildRspTail(tail);
        memcpy(&rsp[21], tail, 10);
        Nearby_RspReport(low, rsp, 31, 20050);
        Nearby_Service(20050, 1);
        assert(activity_events == 0); /* baseline sequences are silent */
        rsp[21 + 5] = 0x01U; /* peer chest angry */
        rsp[21 + 7] = 0x03U; /* peer wink sequence */
        Nearby_RspReport(low, rsp, 31, 20100);
        Nearby_Service(20100, 1);
        assert(remote_angry && activity_events == 1);
        Nearby_RspReport(low, rsp, 31, 20200);
        Nearby_Service(20200, 1);
        assert(activity_events == 1);
        /* Explicit level release clears immediately. */
        rsp[21 + 5] = 0U;
        Nearby_RspReport(low, rsp, 31, 20250);
        Nearby_Service(20250, 1);
        assert(!remote_angry);
        /* A dropped final advertisement still times out after one second. */
        rsp[21 + 5] = 0x01U;
        Nearby_RspReport(low, rsp, 31, 20300);
        Nearby_Service(20300, 1);
        assert(remote_angry);
        Nearby_Service(21299, 1);
        assert(remote_angry);
        Nearby_Service(21300, 1);
        assert(!remote_angry);
        rsp[21 + 6] = 5U; /* peer charging level */
        Nearby_RspReport(low, rsp, 31, 21400);
        Nearby_Service(21400, 1);
        assert(remote_charge == 19U);
        rsp[21 + 6] = 0U;
        rsp[21 + 8] = 1U; /* release sequence */
        Nearby_RspReport(low, rsp, 31, 21500);
        Nearby_Service(21500, 1);
        assert(remote_charge == 0U && activity_events == 2);
    }
    test_chest = 1;
    Nearby_Service(23201, 1);
    assert(nearby.rsp_flags == 0x01U && nearby.rsp_dirty);
    nearby.rsp_dirty = 0;
    test_chest = 0;
    test_charge = 5;
    test_release = 1;
    Nearby_Service(23202, 1);
    assert(nearby.rsp_charge == 5U && nearby.rsp_release_seq == 1U &&
           nearby.rsp_dirty);
    nearby.rsp_dirty = 0;
    test_head = 1;
    Nearby_Service(23203, 1);
    assert(nearby.rsp_flags == 0U && nearby.rsp_wink_seq == 1U &&
           nearby.rsp_dirty);
    test_locked = 1;
    nearby.rsp_dirty = 0;
    Nearby_Service(23204, 1);
    assert(nearby.rsp_wink_seq == 1U && !nearby.rsp_dirty);
    test_locked = 0;
    test_head = 0;
    puts("nearby: PASS");
    return 0;
}
