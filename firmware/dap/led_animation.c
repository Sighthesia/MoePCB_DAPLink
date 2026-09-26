#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"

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

static uint16_t random_state;
static uint8_t flash[WS2812_TOTAL_COUNT];
static uint8_t event_wait;
static uint8_t ripple_head;
static uint8_t ripple_direction;
static uint8_t ripple_remaining;
static uint8_t ripple_wait;
static uint8_t ripple_events;
static uint8_t sweep_active;
static uint8_t sweep_index;
static uint8_t sweep_wait;
static uint32_t next_frame_cycles;

static uint32_t LED_ReadCycles(void)
{
    uint32_t cycles;
    __asm__ volatile ("rdcycle %0" : "=r"(cycles));
    return cycles;
}

static uint16_t NextRandom(void)
{
    uint16_t bit = (uint16_t)((random_state ^ (random_state >> 1U)) & 1U);
    random_state = (uint16_t)((random_state >> 1U) | (bit << 15U));
    return random_state;
}

static void ColorFromHue(uint16_t hue, uint8_t saturation, uint8_t value,
                         uint8_t *red, uint8_t *green, uint8_t *blue)
{
    uint16_t offset = hue % WS2812_HUE_STEPS;
    uint16_t sector = offset >> 8U;
    uint16_t position = offset & 255U;
    uint16_t inverse_saturation = 255U - saturation;
    uint16_t p = (uint16_t)value * inverse_saturation / 255U;
    uint16_t q = (uint16_t)value * (255U - ((uint16_t)saturation * position / 255U)) / 255U;
    uint16_t t = (uint16_t)value * (255U - ((uint16_t)saturation * (255U - position) / 255U)) / 255U;
    switch (sector) {
        case 0U: *red=value; *green=(uint8_t)t; *blue=(uint8_t)p; break;
        case 1U: *red=(uint8_t)q; *green=value; *blue=(uint8_t)p; break;
        case 2U: *red=(uint8_t)p; *green=value; *blue=(uint8_t)t; break;
        case 3U: *red=(uint8_t)p; *green=(uint8_t)q; *blue=value; break;
        case 4U: *red=(uint8_t)t; *green=(uint8_t)p; *blue=value; break;
        default: *red=value; *green=(uint8_t)p; *blue=(uint8_t)q; break;
    }
}

static void SetLogicalPixel(uint8_t logical_pixel, uint8_t red, uint8_t green, uint8_t blue)
{
    if (logical_pixel < WS2812_LEFT_COUNT) {
        WS2812_SetPixel(WS2812_STRIP_LEFT,
                        (uint8_t)(WS2812_LEFT_COUNT - 1U - logical_pixel), red, green, blue);
    } else {
        WS2812_SetPixel(WS2812_STRIP_RIGHT,
                        (uint8_t)(logical_pixel - WS2812_LEFT_COUNT), red, green, blue);
    }
}

static void DecayFlash(void)
{
    uint8_t i;
    for (i = 0U; i < WS2812_TOTAL_COUNT; ++i) {
        flash[i] = (flash[i] > WS2812_FLASH_DECAY) ?
                   (uint8_t)(flash[i] - WS2812_FLASH_DECAY) : 0U;
    }
}

static void RenderFrame(void)
{
    uint8_t i;
    for (i = 0U; i < WS2812_TOTAL_COUNT; ++i) {
        uint16_t hue = (uint16_t)((uint32_t)i * WS2812_HUE_STEPS / WS2812_TOTAL_COUNT);
        uint8_t value = flash[i] == 0U ? WS2812_BASE_VALUE : flash[i];
        uint8_t saturation = flash[i] == 0U ? WS2812_BASE_SATURATION : WS2812_FLASH_SATURATION;
        uint8_t red, green, blue;
        ColorFromHue(hue, saturation, value, &red, &green, &blue);
        SetLogicalPixel(i, red, green, blue);
    }
}

static uint8_t RandomFlashValue(uint16_t value)
{
    return (uint8_t)(WS2812_FLASH_MIN + (value % (WS2812_FLASH_MAX - WS2812_FLASH_MIN + 1U)));
}

static void StartRipple(void)
{
    uint16_t value = NextRandom();
    ripple_head = (uint8_t)(value % WS2812_TOTAL_COUNT);
    ripple_direction = ((value & 3U) == 0U) ? 0U : 1U;
    ripple_remaining = (uint8_t)(1U + ((value >> 3U) & 3U));
    flash[ripple_head] = RandomFlashValue(value >> 5U);
}

static void AdvanceRipple(uint16_t random_value)
{
    uint8_t next = ripple_head;
    if (ripple_remaining == 0U) return;
    if (ripple_direction != 0U) {
        if (next + 1U >= WS2812_TOTAL_COUNT) { ripple_remaining = 0U; return; }
        ++next;
    } else {
        if (next == 0U) { ripple_remaining = 0U; return; }
        --next;
    }
    ripple_head = next;
    flash[next] = RandomFlashValue(random_value);
    --ripple_remaining;
}

static void StartSweep(void)
{
    uint8_t i;
    for (i = 0U; i < WS2812_TOTAL_COUNT; ++i) flash[i] = 0U;
    sweep_index = 0U;
    sweep_wait = 0U;
}

static void AdvanceSweep(uint16_t random_value)
{
    uint8_t i;
    if (sweep_wait > 0U) { --sweep_wait; return; }
    for (i = 0U; i < WS2812_TOTAL_COUNT; ++i) flash[i] = 0U;
    if (sweep_index < WS2812_TOTAL_COUNT) {
        flash[sweep_index] = RandomFlashValue(random_value);
        ++sweep_index;
        sweep_wait = WS2812_SWEEP_HOLD_FRAMES;
    }
}

static void AdvanceFrame(void)
{
    DecayFlash();
    if (sweep_active != 0U) {
        AdvanceSweep(NextRandom());
        if (sweep_index >= WS2812_TOTAL_COUNT && sweep_wait == 0U) {
            sweep_active = 0U; ripple_events = 0U; event_wait = WS2812_EVENT_MIN_FRAMES;
        }
    } else if (ripple_remaining != 0U) {
        if (ripple_wait > 0U) --ripple_wait;
        else { AdvanceRipple(NextRandom()); ripple_wait = WS2812_RIPPLE_STEP_FRAMES; }
    } else if (event_wait > 0U) {
        --event_wait;
    } else if (ripple_events >= WS2812_RIPPLE_EVENTS) {
        sweep_active = 1U; StartSweep();
    } else {
        StartRipple(); ripple_wait = WS2812_RIPPLE_STEP_FRAMES; ++ripple_events;
        event_wait = (uint8_t)(WS2812_EVENT_MIN_FRAMES +
            (NextRandom() % (WS2812_EVENT_MAX_FRAMES - WS2812_EVENT_MIN_FRAMES + 1U)));
    }
    RenderFrame();
    WS2812_ShowAll();
}

void LED_Animation_Init(void)
{
    uint8_t i;

    random_state = 0xA57BU;
    event_wait = WS2812_EVENT_MIN_FRAMES;
    ripple_head = 0U; ripple_direction = 1U; ripple_remaining = 0U;
    ripple_wait = WS2812_RIPPLE_STEP_FRAMES; ripple_events = 0U;
    sweep_active = 0U; sweep_index = 0U; sweep_wait = 0U;
    for (i = 0U; i < WS2812_TOTAL_COUNT; ++i) flash[i] = 0U;
    RenderFrame();
    WS2812_ShowAll();
    next_frame_cycles = LED_ReadCycles();
}

void LED_Animation_Service(void)
{
    uint32_t now = LED_ReadCycles();
    if ((int32_t)(now - next_frame_cycles) < 0) return;
    AdvanceFrame();
    next_frame_cycles = LED_ReadCycles() + SystemCoreClock / 100U;
}
