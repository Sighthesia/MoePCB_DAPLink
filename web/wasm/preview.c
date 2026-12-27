#include "led_animation.c"
static uint8_t rgb[18];
void WS2812_Init(void) {}
void WS2812_Clear(void) {}
void WS2812_Show(void) {}
void Backlight_Init(void) {}
void Backlight_Set(uint8_t on) { (void)on; }
void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b) {
    rgb[i*3] = r;
    rgb[i*3+1] = g;
    rgb[i*3+2] = b;
}
uint8_t *step(void) {
    for (unsigned i=0; i<10; i++) {
        SysTick->SR = 1;
        LED_Animation_Service();
    }
    return rgb;
}
uint8_t *sequence(void) {
    static uint8_t data[50];
    return data;
}
