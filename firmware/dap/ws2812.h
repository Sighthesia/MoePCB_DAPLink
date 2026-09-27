#ifndef CIRNO_WS2812_H
#define CIRNO_WS2812_H

#include <stdint.h>

/* Six WS2812B-2020 devices, chained LED6 -> LED7 -> LED8 -> LED5 -> LED4 -> LED3
 * in Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt. */
#define WS2812_LED_COUNT  6U

void WS2812_Init(void);
/* Logical pixel zero is the first LED wired to the MCU, which sits at the
 * board's upper-right corner. Logical indices follow the physical chain. */
void WS2812_SetPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
/* Bypasses the logical-to-physical rotation; used to identify chain positions. */
void WS2812_SetPhysicalPixel(uint8_t index, uint8_t red, uint8_t green,
                             uint8_t blue);
void WS2812_Clear(void);
void WS2812_Show(void);

#endif
