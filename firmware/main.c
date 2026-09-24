#include "ch32v20x.h"
#include "ws2812.h"

static void Delay250Ms(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = SystemCoreClock / 32U - 1U;
    SysTick->CTLR = 1U;
    while((SysTick->SR & 1U) == 0U)
    {
    }
    SysTick->CTLR = 0;
}

int main(void)
{
    static const uint8_t colors[][3] = {
        {255U, 0U, 0U},
        {0U, 255U, 0U},
        {0U, 0U, 255U}
    };
    WS2812_Strip strip = WS2812_STRIP_LEFT;
    uint8_t pixel = 0U;
    uint8_t color = 0U;

    SystemCoreClockUpdate();
    WS2812_Init();
    WS2812_Clear(WS2812_STRIP_LEFT);
    WS2812_Clear(WS2812_STRIP_RIGHT);
    WS2812_ShowAll();

    while(1)
    {
        WS2812_Clear(WS2812_STRIP_LEFT);
        WS2812_Clear(WS2812_STRIP_RIGHT);
        WS2812_SetPixel(strip, pixel,
                        colors[color][0], colors[color][1], colors[color][2]);
        WS2812_ShowAll();
        Delay250Ms();

        ++color;
        if (color >= (uint8_t)(sizeof(colors) / sizeof(colors[0])))
        {
            color = 0U;
            ++pixel;
            if ((strip == WS2812_STRIP_LEFT && pixel >= WS2812_LEFT_COUNT) ||
                (strip == WS2812_STRIP_RIGHT && pixel >= WS2812_RIGHT_COUNT))
            {
                pixel = 0U;
                strip = (strip == WS2812_STRIP_LEFT) ?
                        WS2812_STRIP_RIGHT : WS2812_STRIP_LEFT;
            }
        }
    }
}
