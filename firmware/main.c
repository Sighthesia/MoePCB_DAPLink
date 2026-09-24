#include "ch32v20x.h"
#include "ws2812.h"

#define WS2812_HUE_STEPS          1536U
#define WS2812_TOTAL_COUNT        (WS2812_LEFT_COUNT + WS2812_RIGHT_COUNT)
#define WS2812_BASE_VALUE         3U
#define WS2812_BASE_SATURATION    128U
#define WS2812_FLASH_MIN          26U
#define WS2812_FLASH_MAX          51U
#define WS2812_FLASH_SATURATION   220U
#define WS2812_FLASH_DECAY        1U
#define WS2812_EVENT_MIN_FRAMES   80U
#define WS2812_EVENT_MAX_FRAMES   160U
#define WS2812_RIPPLE_STEP_FRAMES 8U
#define WS2812_RIPPLE_EVENTS      6U
#define WS2812_SWEEP_HOLD_FRAMES  12U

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

static void ColorFromHue(uint16_t hue, uint8_t saturation, uint8_t value,
                         uint8_t *red, uint8_t *green, uint8_t *blue)
{
    uint16_t offset = hue % WS2812_HUE_STEPS;
    uint16_t sector = offset >> 8U;
    uint16_t position = offset & 255U;
    uint16_t inverse_saturation = 255U - saturation;
    uint16_t p = (uint16_t)value * inverse_saturation / 255U;
    uint16_t q = (uint16_t)value *
                 (255U - ((uint16_t)saturation * position / 255U)) / 255U;
    uint16_t t = (uint16_t)value *
                 (255U - ((uint16_t)saturation * (255U - position) /
                          255U)) / 255U;

    switch (sector)
    {
        case 0U:
            *red = value;
            *green = (uint8_t)t;
            *blue = (uint8_t)p;
            break;
        case 1U:
            *red = (uint8_t)q;
            *green = value;
            *blue = (uint8_t)p;
            break;
        case 2U:
            *red = (uint8_t)p;
            *green = value;
            *blue = (uint8_t)t;
            break;
        case 3U:
            *red = (uint8_t)p;
            *green = (uint8_t)q;
            *blue = value;
            break;
        case 4U:
            *red = (uint8_t)t;
            *green = (uint8_t)p;
            *blue = value;
            break;
        default:
            *red = value;
            *green = (uint8_t)p;
            *blue = (uint8_t)q;
            break;
    }
}

static uint16_t LogicalHue(uint8_t logical_pixel)
{
    return (uint16_t)((uint32_t)logical_pixel * WS2812_HUE_STEPS /
                      WS2812_TOTAL_COUNT);
}

static void SetLogicalPixel(uint8_t logical_pixel, uint8_t red,
                            uint8_t green, uint8_t blue)
{
    uint8_t left_index;
    uint8_t right_index;

    if (logical_pixel < WS2812_LEFT_COUNT)
    {
        left_index = (uint8_t)(WS2812_LEFT_COUNT - 1U - logical_pixel);
        WS2812_SetPixel(WS2812_STRIP_LEFT, left_index,
                        red, green, blue);
    }
    else
    {
        right_index = (uint8_t)(logical_pixel - WS2812_LEFT_COUNT);
        WS2812_SetPixel(WS2812_STRIP_RIGHT, right_index,
                        red, green, blue);
    }
}

static void DecayFlash(uint8_t *flash)
{
    uint8_t logical_pixel;

    for (logical_pixel = 0U;
         logical_pixel < WS2812_TOTAL_COUNT;
         ++logical_pixel)
    {
        if (flash[logical_pixel] > WS2812_FLASH_DECAY)
        {
            flash[logical_pixel] -= WS2812_FLASH_DECAY;
        }
        else
        {
            flash[logical_pixel] = 0U;
        }
    }
}

static void RenderFrame(const uint8_t *flash)
{
    uint8_t logical_pixel;
    uint16_t hue;
    uint8_t value;
    uint8_t saturation;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    for (logical_pixel = 0U;
         logical_pixel < WS2812_TOTAL_COUNT;
         ++logical_pixel)
    {
        hue = LogicalHue(logical_pixel);
        if (flash[logical_pixel] == 0U)
        {
            value = WS2812_BASE_VALUE;
            saturation = WS2812_BASE_SATURATION;
        }
        else
        {
            value = flash[logical_pixel];
            saturation = WS2812_FLASH_SATURATION;
        }
        ColorFromHue(hue, saturation, value, &red, &green, &blue);
        SetLogicalPixel(logical_pixel, red, green, blue);
    }
}

static uint8_t RandomFlashValue(uint16_t random_value)
{
    return (uint8_t)(WS2812_FLASH_MIN +
                     (random_value %
                      (WS2812_FLASH_MAX - WS2812_FLASH_MIN + 1U)));
}

static void StartRipple(uint8_t *flash, uint8_t *head, uint8_t *direction,
                        uint8_t *remaining, uint16_t random_value)
{
    *head = (uint8_t)(random_value % WS2812_TOTAL_COUNT);
    *direction = ((random_value & 3U) == 0U) ? 0U : 1U;
    *remaining = (uint8_t)(1U + ((random_value >> 3U) & 3U));
    flash[*head] = RandomFlashValue(random_value >> 5U);
}

static void AdvanceRipple(uint8_t *flash, uint8_t *head, uint8_t direction,
                          uint8_t *remaining, uint16_t random_value)
{
    uint8_t next = *head;

    if (*remaining == 0U)
    {
        return;
    }

    if (direction != 0U)
    {
        if (next + 1U >= WS2812_TOTAL_COUNT)
        {
            *remaining = 0U;
            return;
        }
        ++next;
    }
    else
    {
        if (next == 0U)
        {
            *remaining = 0U;
            return;
        }
        --next;
    }

    *head = next;
    flash[next] = RandomFlashValue(random_value);
    --(*remaining);
}

static void StartSweep(uint8_t *flash, uint8_t *sweep_index,
                       uint8_t *sweep_wait)
{
    uint8_t logical_pixel;

    for (logical_pixel = 0U;
         logical_pixel < WS2812_TOTAL_COUNT;
         ++logical_pixel)
    {
        flash[logical_pixel] = 0U;
    }
    *sweep_index = 0U;
    *sweep_wait = 0U;
}

static void AdvanceSweep(uint8_t *flash, uint8_t *sweep_index,
                         uint8_t *sweep_wait, uint16_t random_value)
{
    uint8_t logical_pixel;

    if (*sweep_wait > 0U)
    {
        --(*sweep_wait);
        return;
    }

    for (logical_pixel = 0U;
         logical_pixel < WS2812_TOTAL_COUNT;
         ++logical_pixel)
    {
        flash[logical_pixel] = 0U;
    }
    if (*sweep_index < WS2812_TOTAL_COUNT)
    {
        flash[*sweep_index] = RandomFlashValue(random_value);
        ++(*sweep_index);
        *sweep_wait = WS2812_SWEEP_HOLD_FRAMES;
    }
}

int main(void)
{
    uint16_t random_state = 0xA57BU;
    uint8_t flash[WS2812_TOTAL_COUNT] = {0};
    uint8_t event_wait = WS2812_EVENT_MIN_FRAMES;
    uint8_t ripple_head = 0U;
    uint8_t ripple_direction = 1U;
    uint8_t ripple_remaining = 0U;
    uint8_t ripple_wait = WS2812_RIPPLE_STEP_FRAMES;
    uint8_t ripple_events = 0U;
    uint8_t sweep_active = 0U;
    uint8_t sweep_index = 0U;
    uint8_t sweep_wait = 0U;

    SystemCoreClockUpdate();
    WS2812_Init();
    RenderFrame(flash);
    WS2812_ShowAll();

    while(1)
    {
        DecayFlash(flash);
        if (sweep_active != 0U)
        {
            AdvanceSweep(flash, &sweep_index, &sweep_wait,
                         NextRandom(&random_state));
            if (sweep_index >= WS2812_TOTAL_COUNT && sweep_wait == 0U)
            {
                sweep_active = 0U;
                ripple_events = 0U;
                event_wait = WS2812_EVENT_MIN_FRAMES;
            }
        }
        else if (ripple_remaining != 0U)
        {
            if (ripple_wait > 0U)
            {
                --ripple_wait;
            }
            else
            {
                AdvanceRipple(flash, &ripple_head, ripple_direction,
                              &ripple_remaining,
                              NextRandom(&random_state));
                ripple_wait = WS2812_RIPPLE_STEP_FRAMES;
            }
        }
        else if (event_wait > 0U)
        {
            --event_wait;
        }
        else if (ripple_events >= WS2812_RIPPLE_EVENTS)
        {
            sweep_active = 1U;
            StartSweep(flash, &sweep_index, &sweep_wait);
        }
        else
        {
            StartRipple(flash, &ripple_head, &ripple_direction,
                        &ripple_remaining, NextRandom(&random_state));
            ripple_wait = WS2812_RIPPLE_STEP_FRAMES;
            ++ripple_events;
            event_wait = (uint8_t)(WS2812_EVENT_MIN_FRAMES +
                                   (NextRandom(&random_state) %
                                    (WS2812_EVENT_MAX_FRAMES -
                                     WS2812_EVENT_MIN_FRAMES + 1U)));
        }

        RenderFrame(flash);
        WS2812_ShowAll();
        Delay10Ms();
    }
}
