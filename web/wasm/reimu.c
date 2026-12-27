/* Reimu firmware 621d468. Capture the two strip buffers in chain order. */
#include "reimu/led_animation.c"
static uint8_t rgb[36];
void WS2812_SetPixel(WS2812_Strip strip, uint8_t index, uint8_t r, uint8_t g, uint8_t b) {
    unsigned i = ((strip == WS2812_STRIP_LEFT ? 0 : WS2812_LEFT_COUNT) + index) * 3;
    rgb[i] = r;
    rgb[i+1] = g;
    rgb[i+2] = b;
}
void WS2812_ShowAll(void) {}
uint8_t *step(void) { AdvanceFrame(); return rgb; }
