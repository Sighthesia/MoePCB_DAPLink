#ifndef MOEPCB_CONTROL_H
#define MOEPCB_CONTROL_H
#include "led_animation.h"
#include "moepcb_device_id.h"

static inline void MoEPCB_IdentityReply(uint8_t *out)
{
    out[0] = 0x64U;
    out[1] = MoEPCB_DeviceIdRead(out + 2) == 0;
}

/* Both transports pass version, pattern, level, locate. */
static inline int MoEPCB_LightValid(const uint8_t *p)
{
    return p[0] == 1U && (p[1] < LED_PATTERN_COUNT || p[1] == 255U) &&
           (p[2] <= 3U || p[2] == 255U) && p[3] <= 1U &&
           (p[1] != 255U || p[2] != 255U || p[3] != 0U);
}

static inline void MoEPCB_LightReply(const uint8_t *p, int allowed, uint8_t *out)
{
    int ok = allowed && MoEPCB_LightValid(p);
    if (ok && (p[1] != 255U || p[2] != 255U))
        ok = LED_Animation_HostControlSet(p[1], p[2]) == 0;
    if (ok && p[3]) LED_Animation_HostLocate();
    out[0] = 0x65U;
    out[1] = (uint8_t)ok;
    out[2] = LED_Animation_DisplayPattern();
    out[3] = LED_Animation_DisplayBrightness();
}
#endif
