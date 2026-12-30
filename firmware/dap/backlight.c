/* backlight.c - PA6 backlight LED, the counterpart of MoePCB's LED0
 *
 * The board carries exactly one single-colour LED, on PA6 (cirno netlist
 * `LED ; U2.22`, and U2.22 is PA6 in the CH32V208 pin table). Before this
 * module nothing drove it: the WS2812 strip cannot express "yes, I got that",
 * which is what the reference's acknowledge() flashes this LED for.
 *
 * Kept as its own file so led_animation.c only has to say *when* the light
 * goes on and never *how* a GPIO is driven.
 *
 * Reference (the acknowledge() / LED0 convention, including the active-low
 * polarity and the "dark at power-up" default in begin()):
 *   MoePCB, MIT, Copyright 2023 Mizuhasi Yukkie
 *   https://github.com/MizuhasiYukkie/MoePCB
 */
#include "ch32v20x.h"
#include "backlight.h"

#ifdef CIRNO_BACKLIGHT_ACTIVE_HIGH
#define BACKLIGHT_ON  Bit_SET
#define BACKLIGHT_OFF Bit_RESET
#else
#define BACKLIGHT_ON  Bit_RESET
#define BACKLIGHT_OFF Bit_SET
#endif

#define BACKLIGHT_GPIO  GPIOA
#define BACKLIGHT_PIN   GPIO_Pin_6

void Backlight_Init(void)
{
#if defined(BOARD_REIMU)
    /* Netlist_ReimuMoePCB_DAPLink_2026-12-30.tel leaves PA6 unconnected; no
     * single-colour backlight LED is populated on this board. */
    return;
#else
    GPIO_InitTypeDef gpio = {0};

    /* WS2812_Init() already enabled GPIOA; the enable is idempotent and
     * calling it keeps this module usable on its own. */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    gpio.GPIO_Pin = BACKLIGHT_PIN;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(BACKLIGHT_GPIO, &gpio);
    /* Dark at power-up, like the reference's begin() ending in
     * digitalWrite(LED0, HIGH) // OFF. */
    GPIO_WriteBit(BACKLIGHT_GPIO, BACKLIGHT_PIN, BACKLIGHT_OFF);
#endif
}

void Backlight_Set(uint8_t on)
{
#if defined(BOARD_REIMU)
    (void)on;
#else
    GPIO_WriteBit(BACKLIGHT_GPIO, BACKLIGHT_PIN,
                  (on != 0U) ? BACKLIGHT_ON : BACKLIGHT_OFF);
#endif
}
