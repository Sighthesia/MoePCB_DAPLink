#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "led_animation.h"
#include "moepcb_nearby.h"

static unsigned starts, clears, adjusts;
static int32_t offset;
static uint8_t active, preview;

uint8_t LED_Animation_SyncEngaged(void) { return active; }
uint8_t LED_Animation_HostPreview(void) { return preview; }
uint8_t LED_Animation_Pattern(void) { return 6; }
uint8_t LED_Animation_Brightness(void) { return 2; }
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
    active = 0;
    packet[27]++;
    Nearby_Report(low, packet, 31, 6002);
    Nearby_Service(6002, 1);
    assert(nearby.role == NEAR_FOLLOW && nearby.local_hold && !active);
    /* A still-present peer keeps the hold alive and the shared style intact. */
    packet[27]++;
    Nearby_Report(low, packet, 31, 7000);
    Nearby_Service(7000, 1);
    assert(nearby.local_hold && !active && nearby.style == (6U | (2U << 3)));
    Nearby_Service(10001, 1);
    assert(nearby.local_hold && !active);
    Nearby_Service(10002, 1);
    assert(!nearby.local_hold && active && starts == 4 && nearby.role == NEAR_FOLLOW);
    puts("nearby: PASS");
    return 0;
}
