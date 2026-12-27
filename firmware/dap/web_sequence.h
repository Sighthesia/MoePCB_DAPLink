#ifndef MOEPCB_WEB_SEQUENCE_H
#define MOEPCB_WEB_SEQUENCE_H
#include <stdint.h>

/* One HID report, no staging or flash. Four RGB565 keyframes at most.
 * Hold the host preview for 3000 rendered ticks, then resume the live style. */
typedef struct {
    uint8_t rgb[4][18];
    uint8_t count, duration, frame, elapsed;
    uint16_t left;
} WebSequence;

static inline uint8_t WebSequence_Start(WebSequence *s, const uint8_t *data)
{
    if (data[0] > 4 || data[1] < 20 || data[1] > 200) return 0;
    s->count = data[0];
    s->duration = data[1];
    s->elapsed = s->frame = 0;
    s->left = s->count ? 3000 : 0;
    for (unsigned f = 0; f < s->count; f++)
        for (unsigned i = 0; i < 6; i++)
        {
            const uint8_t *in = data + 2 + f*12 + i*2;
            unsigned c = in[0] | (in[1] << 8);
            /* Limit each channel to 64, independently of the saved level. */
            uint8_t *out = s->rgb[f] + i*3;
            out[0] = (c >> 11)*64/31;
            out[1] = ((c >> 5)&63)*64/63;
            out[2] = (c&31)*64/31;
        }
    return 1;
}

static inline void WebSequence_Tick(WebSequence *s, uint8_t *pixels)
{
    unsigned next = (s->frame + 1U) % s->count;
    for (unsigned i = 0; i < 18; ++i)
        pixels[i] = (s->rgb[s->frame][i]*(s->duration-s->elapsed)
                   + s->rgb[next][i]*s->elapsed) / s->duration;
    if (++s->elapsed == s->duration)
    {
        s->elapsed = 0;
        s->frame = (uint8_t)next;
    }
    --s->left;
}
#endif
