#include "ch32v20x.h"
#include "ws2812.h"

#define WS2812_BASE_RED       3U
#define WS2812_BASE_GREEN     3U
#define WS2812_BASE_BLUE      2U
#define WS2812_TOTAL_COUNT    (WS2812_LEFT_COUNT + WS2812_RIGHT_COUNT)
#define WS2812_SPARKLE_MIN    23U
#define WS2812_SPARKLE_MAX    48U
#define WS2812_SPARKLE_DECAY  2U
#define WS2812_EVENT_MIN_FRAMES 40U
#define WS2812_EVENT_MAX_FRAMES 80U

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

static uint16_t NextRandom(uint16_t *state)
{
    uint16_t bit = (uint16_t)((*state ^ (*state >> 1U)) & 1U);

    *state = (uint16_t)((*state >> 1U) | (bit << 15U));
    return *state;
}

static uint8_t AddSparkle(uint8_t base, uint8_t sparkle)
{
    uint16_t value = (uint16_t)base + sparkle;

    return (value > 255U) ? 255U : (uint8_t)value;
}

static void SetLogicalPixel(uint8_t logical_pixel, uint8_t red,
                            uint8_t green, uint8_t blue)
{
    uint8_t right_index;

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

static void StartRipple(uint8_t *sparkle, uint8_t center, uint8_t mode,
                        uint16_t random_value)
{
    uint8_t amount = (uint8_t)(WS2812_SPARKLE_MIN +
                               (random_value %
                                (WS2812_SPARKLE_MAX - WS2812_SPARKLE_MIN +
                                 1U)));
    uint8_t neighbor;

    sparkle[center] = amount;
    if (mode == 0U)
    {
        return;
    }

    if ((random_value & 1U) != 0U && center > 0U)
    {
        neighbor = (uint8_t)(center - 1U);
    }
    else if (center + 1U < WS2812_TOTAL_COUNT)
    {
        neighbor = (uint8_t)(center + 1U);
    }
    else
    {
        return;
    }
    if (neighbor < WS2812_TOTAL_COUNT)
    {
        sparkle[neighbor] = (uint8_t)(amount * 2U / 3U);
    }

    if (mode == 2U)
    {
        if ((random_value & 1U) != 0U)
        {
            if (center > 1U)
            {
                sparkle[center - 2U] = (uint8_t)(amount / 3U);
            }
        }
        else if (center + 2U < WS2812_TOTAL_COUNT)
        {
            sparkle[center + 2U] = (uint8_t)(amount / 3U);
        }
    }
}

int main(void)
{
    uint16_t random_state = 0xA57BU;
    uint8_t sparkle[WS2812_TOTAL_COUNT] = {0};
    uint8_t logical_pixel;
    uint8_t event_wait = WS2812_EVENT_MIN_FRAMES;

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
            if (sparkle[logical_pixel] > WS2812_SPARKLE_DECAY)
            {
                sparkle[logical_pixel] -= WS2812_SPARKLE_DECAY;
            }
            else
            {
                sparkle[logical_pixel] = 0U;
            }

            SetLogicalPixel(logical_pixel,
                            AddSparkle(WS2812_BASE_RED,
                                       sparkle[logical_pixel]),
                            AddSparkle(WS2812_BASE_GREEN,
                                       sparkle[logical_pixel]),
                            AddSparkle(WS2812_BASE_BLUE,
                                       (uint8_t)(sparkle[logical_pixel] +
                                                 sparkle[logical_pixel] / 8U)));
        }

        if (event_wait > 0U)
        {
            --event_wait;
        }
        else
        {
            StartRipple(sparkle, (uint8_t)(NextRandom(&random_state) %
                                           WS2812_TOTAL_COUNT),
                        (uint8_t)(NextRandom(&random_state) % 3U),
                        random_state);
            event_wait = (uint8_t)(WS2812_EVENT_MIN_FRAMES +
                                   (NextRandom(&random_state) %
                                    (WS2812_EVENT_MAX_FRAMES -
                                     WS2812_EVENT_MIN_FRAMES + 1U)));
        }

        WS2812_ShowAll();
        Delay10Ms();
    }
}
