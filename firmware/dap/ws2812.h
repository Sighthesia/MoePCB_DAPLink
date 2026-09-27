#ifndef CIRNO_WS2812_H
#define CIRNO_WS2812_H

#include <stdint.h>

/* Six WS2812B-2020 devices, chained LED6 -> LED7 -> LED8 -> LED5 -> LED4 -> LED3
 * in Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt. The chain runs clockwise from
 * the lower-left corner to the lower-right one. */
#define WS2812_LED_COUNT  6U

void WS2812_Init(void);
/* Logical pixel zero is the chain's THIRD device (the upper-left LED); logical
 * indices follow the chain direction, so the cycle runs 3,4,5,6,1,2,3,... */
void WS2812_SetPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
/* Bypasses the logical-to-physical rotation; used to identify chain positions. */
void WS2812_SetPhysicalPixel(uint8_t index, uint8_t red, uint8_t green,
                             uint8_t blue);
void WS2812_Clear(void);
void WS2812_Show(void);

#endif
