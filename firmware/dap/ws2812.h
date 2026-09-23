#ifndef REIMU_WS2812_H
#define REIMU_WS2812_H

#include <stdint.h>

#define WS2812_LEFT_COUNT  5U
#define WS2812_RIGHT_COUNT 7U

typedef enum {
    WS2812_STRIP_LEFT = 0,
    WS2812_STRIP_RIGHT = 1
} WS2812_Strip;

void WS2812_Init(void);
/* Pixel indices are zero-based; colors use RGB arguments and transmit as GRB. */
void WS2812_SetPixel(WS2812_Strip strip, uint8_t index,
                     uint8_t red, uint8_t green, uint8_t blue);
void WS2812_Clear(WS2812_Strip strip);
void WS2812_Show(WS2812_Strip strip);
void WS2812_ShowAll(void);

#endif
