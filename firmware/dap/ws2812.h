#ifndef CIRNO_WS2812_H
#define CIRNO_WS2812_H

#include <stdint.h>

#define WS2812_LED_COUNT  12U

void WS2812_Init(void);
/* Pixel zero is the board's lower-right LED; indices increase counterclockwise. */
void WS2812_SetPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
void WS2812_Clear(void);
void WS2812_Show(void);

#endif
