#ifndef CIRNO_WS2812_H
#define CIRNO_WS2812_H

#include <stdint.h>

#if defined(BOARD_REIMU)
/* Twelve WS2812B-2020 devices split across two chains in
 * Netlist_ReimuMoePCB_DAPLink_2026-12-30.tel:
 *   left  (PB13/U2.36, 5 LEDs): LED22 -> LED23 -> LED24 -> LED25 -> LED3
 *   right (PA2/U2.16,  7 LEDs): LED21 -> LED20 -> LED16 -> LED19 -> LED18 -> LED17 -> LED15
 * Logical indices 0..4 address the left chain; 5..11 address the right chain. */
#define WS2812_LEFT_COUNT   5U
#define WS2812_RIGHT_COUNT  7U
#define WS2812_LED_COUNT    (WS2812_LEFT_COUNT + WS2812_RIGHT_COUNT)
#else
/* Six WS2812B-2020 devices, chained LED6 -> LED7 -> LED8 -> LED5 -> LED4 -> LED3
 * in Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt. The chain runs clockwise from
 * the lower-left corner to the lower-right one. */
#define WS2812_LED_COUNT  6U
#endif

void WS2812_Init(void);
/* Logical pixel zero is the chain's FOURTH device; logical indices follow the
 * chain direction, so the cycle runs 4,5,6,1,2,3,4,... */
void WS2812_SetPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
/* Bypasses the logical-to-physical rotation; used to identify chain positions. */
void WS2812_SetPhysicalPixel(uint8_t index, uint8_t red, uint8_t green,
                             uint8_t blue);
void WS2812_Clear(void);
void WS2812_Show(void);

#endif
