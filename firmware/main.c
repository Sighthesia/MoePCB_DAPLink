#include "ch32v20x.h"
#include "ws2812.h"

#define WS2812_BRIGHTNESS 51U
#define WS2812_HUE_STEPS  1536U
#define WS2812_TOTAL_COUNT (WS2812_LEFT_COUNT + WS2812_RIGHT_COUNT)

static void Delay10Ms(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = SystemCoreClock / 800U - 1U;
    SysTick->CTLR = 1U;
    while((SysTick->SR & 1U) == 0U)
    {
    }
    SysTick->CTLR = 0;
}

static uint8_t ScaleBrightness(uint16_t value)
{
    return (uint8_t)((value * WS2812_BRIGHTNESS) / 255U);
}

static void SpectrumColor(uint16_t hue, uint8_t *red, uint8_t *green,
                          uint8_t *blue)
{
    uint16_t raw_red;
    uint16_t raw_green;
    uint16_t raw_blue;

    hue %= WS2812_HUE_STEPS;
    if (hue < 256U)
    {
        raw_red = 255U;
        raw_green = hue;
        raw_blue = 0U;
    }
    else if (hue < 512U)
    {
        raw_red = 511U - hue;
        raw_green = 255U;
        raw_blue = 0U;
    }
    else if (hue < 768U)
    {
        raw_red = 0U;
        raw_green = 255U;
        raw_blue = hue - 512U;
    }
    else if (hue < 1024U)
    {
        raw_red = 0U;
        raw_green = 1023U - hue;
        raw_blue = 255U;
    }
    else if (hue < 1280U)
    {
        raw_red = hue - 1024U;
        raw_green = 0U;
        raw_blue = 255U;
    }
    else
    {
        raw_red = 255U;
        raw_green = 0U;
        raw_blue = 1535U - hue;
    }

    *red = ScaleBrightness(raw_red);
    *green = ScaleBrightness(raw_green);
    *blue = ScaleBrightness(raw_blue);
}

int main(void)
{
    uint16_t phase = 0U;
    uint8_t logical_pixel;
    uint8_t right_index;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    SystemCoreClockUpdate();
    WS2812_Init();
    WS2812_Clear(WS2812_STRIP_LEFT);
    WS2812_Clear(WS2812_STRIP_RIGHT);
    WS2812_ShowAll();

    while(1)
    {
        for (logical_pixel = 0U;
             logical_pixel < WS2812_TOTAL_COUNT;
             ++logical_pixel)
        {
            SpectrumColor((uint16_t)(phase +
                                     logical_pixel *
                                     (WS2812_HUE_STEPS / WS2812_TOTAL_COUNT)),
                          &red, &green, &blue);
            if (logical_pixel < WS2812_LEFT_COUNT)
            {
                WS2812_SetPixel(WS2812_STRIP_LEFT, logical_pixel,
                                red, green, blue);
            }
            else
            {
                right_index = (uint8_t)(WS2812_RIGHT_COUNT - 1U -
                                        (logical_pixel - WS2812_LEFT_COUNT));
                WS2812_SetPixel(WS2812_STRIP_RIGHT, right_index,
                                red, green, blue);
            }
        }
        WS2812_ShowAll();
        phase = (uint16_t)((phase + 8U) % WS2812_HUE_STEPS);
        Delay10Ms();
    }
}
