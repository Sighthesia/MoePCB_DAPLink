#ifndef MOEPCB_NEARBY_H
#define MOEPCB_NEARBY_H
#include <stdint.h>

enum { NEAR_IDLE, NEAR_MASTER, NEAR_FOLLOW, NEAR_LOCAL };
typedef struct {
    uint8_t self[6], peer[6], prefix[21];
    uint8_t role, style, seen, session, last_flags;
    uint8_t local_hold, local_pattern, local_brightness;
    uint8_t rsp_flags, rsp_charge, rsp_wink_seq, rsp_dirty, last_head;
    uint8_t rsp_release_seq, last_rsp_seq, last_rsp_release_seq, rsp_baseline;
    uint32_t last_seen, last_tick, origin, reports, updates, errors;
    uint32_t angry_until, remote_charge_until;
    int32_t best;
    uint32_t window, local_since;
} nearby_t;

extern nearby_t nearby;
void Nearby_Init(const uint8_t *mac, const uint8_t *adv);
void Nearby_Encode(uint8_t *adv, uint32_t now);
void Nearby_Report(const uint8_t *mac, const uint8_t *adv, uint8_t len, uint32_t now);
void Nearby_RspReport(const uint8_t *mac, const uint8_t *adv, uint8_t len, uint32_t now);
void Nearby_BuildRspTail(uint8_t out[10]);
void Nearby_Service(uint32_t now, uint8_t enabled);
void Nearby_ScanEnable(uint8_t enabled);
#endif
