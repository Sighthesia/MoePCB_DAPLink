#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"

/* Adapted from the MoePCB Cirduino pattern vocabulary:
 * https://github.com/MizuhasiYukkie/MoePCB/blob/main/examples/KNMK-0002A_Cirduino_Basic/KNMK-0002A_Cirduino_Basic.ino
 * The touch controls are intentionally omitted on this DAPLink build. */
#define CIRNO_MODE_BREATH_ICY  0U
#define CIRNO_MODE_ICY_STRONG  1U
#define CIRNO_MODE_GAMING      2U
#define CIRNO_MODE_FRAMES      3000U

#define CIRNO_HUE_STEPS        1536U
#define CIRNO_HUE_DEGREES      360U
#define CIRNO_ICY_HUE          ((190U * CIRNO_HUE_STEPS) / CIRNO_HUE_DEGREES)
#define CIRNO_BREATH_MAX       42U
#define CIRNO_ICY_BASE          10U
#define CIRNO_ICY_TWINKLE_MIN  40U
#define CIRNO_ICY_TWINKLE_MAX  65U
#define CIRNO_ICY_STRONG_MIN   10U
#define CIRNO_ICY_STRONG_MAX   65U
#define CIRNO_GAMING_VALUE      65U

static uint16_t random_state;
static uint8_t mode;
static uint16_t mode_frame;
static uint8_t general_counter;
static uint8_t gaming_counter;
static uint8_t twinkle_value[WS2812_LED_COUNT];
static uint16_t twinkle_hue[WS2812_LED_COUNT];
static uint8_t twinkle_saturation[WS2812_LED_COUNT];
static uint8_t twinkle_last_led;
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

static uint8_t Triangular(uint8_t value)
{
    return (value < 128U) ? value : (uint8_t)(255U - value);
}

static void ColorFromHue(uint16_t hue, uint8_t saturation, uint8_t value,
                         uint8_t *red, uint8_t *green, uint8_t *blue)
{
    uint16_t offset = hue % CIRNO_HUE_STEPS;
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

static uint8_t IcyBrightness(uint8_t index)
{
    uint8_t value = CIRNO_ICY_BASE;

    if (twinkle_value[index] > value)
    {
        value = twinkle_value[index];
    }
    return value;
}

static void StartIcyTwinkle(uint8_t index, uint8_t strong)
{
    uint16_t random_value = NextRandom();

    if (index == twinkle_last_led)
    {
        return;
    }

    if (strong != 0U)
    {
        twinkle_value[index] = (uint8_t)(CIRNO_ICY_STRONG_MIN +
                                         (random_value %
                                          (CIRNO_ICY_STRONG_MAX -
                                           CIRNO_ICY_STRONG_MIN + 1U)));
    }
    else
    {
        twinkle_value[index] = (uint8_t)(CIRNO_ICY_TWINKLE_MIN +
                                         (random_value %
                                          (CIRNO_ICY_TWINKLE_MAX -
                                           CIRNO_ICY_TWINKLE_MIN + 1U)));
    }

    random_value = NextRandom();
    if ((random_value % 100U) < 95U)
    {
        twinkle_hue[index] = (uint16_t)(((140U + (random_value % 111U)) *
                                         CIRNO_HUE_STEPS) /
                                        CIRNO_HUE_DEGREES);
        twinkle_saturation[index] = (uint8_t)(210U +
                                              (NextRandom() % 46U));
    }
    else
    {
        twinkle_hue[index] = (uint16_t)((42U * CIRNO_HUE_STEPS) /
                                        CIRNO_HUE_DEGREES);
        twinkle_saturation[index] = 180U;
    }
    twinkle_last_led = index;
}

static void DecayIcyTwinkles(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (twinkle_value[i] > CIRNO_ICY_BASE)
        {
            --twinkle_value[i];
        }
        else
        {
            twinkle_value[i] = CIRNO_ICY_BASE;
            twinkle_saturation[i] = 255U;
        }
    }
}

static void RenderBreathIcy(void)
{
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t breath_value = (uint8_t)((uint16_t)Triangular(general_counter) *
                                     CIRNO_BREATH_MAX / 127U);

    ColorFromHue(0U, 0U, breath_value, &red, &green, &blue);
    WS2812_SetPixel(0U, red, green, blue);

    for (i = 1U; i < WS2812_LED_COUNT; ++i)
    {
        ColorFromHue(twinkle_value[i] > CIRNO_ICY_BASE ? twinkle_hue[i] :
                     CIRNO_ICY_HUE,
                     twinkle_value[i] > CIRNO_ICY_BASE ?
                     twinkle_saturation[i] : 255U,
                     IcyBrightness(i), &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }
}

static void RenderGaming(void)
{
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t phase_counter = (uint8_t)(gaming_counter - (uint8_t)(i * 20U));
        uint16_t hue = (uint16_t)((uint16_t)phase_counter *
                                  CIRNO_HUE_STEPS / 255U);

        ColorFromHue(hue, 255U, CIRNO_GAMING_VALUE,
                     &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }
}

static void RenderFrame(void)
{
    if (mode == CIRNO_MODE_GAMING)
    {
        RenderGaming();
    }
    else
    {
        RenderBreathIcy();
    }
    WS2812_Show();
}

static void AdvanceFrame(void)
{
    uint8_t i;

    ++general_counter;
    gaming_counter = (uint8_t)(gaming_counter + 6U);
    if (mode_frame < CIRNO_MODE_FRAMES)
    {
        ++mode_frame;
    }
    else
    {
        mode_frame = 0U;
        mode = (uint8_t)((mode + 1U) % 3U);
        for (i = 0U; i < WS2812_LED_COUNT; ++i)
        {
            twinkle_value[i] = CIRNO_ICY_BASE;
        }
    }

    DecayIcyTwinkles();
    if (mode == CIRNO_MODE_BREATH_ICY && (NextRandom() % 200U) == 0U)
    {
        StartIcyTwinkle((uint8_t)(1U + (NextRandom() %
                                        (WS2812_LED_COUNT - 1U))), 0U);
    }
    else if (mode == CIRNO_MODE_ICY_STRONG && (NextRandom() % 50U) == 0U)
    {
        StartIcyTwinkle((uint8_t)(1U + (NextRandom() %
                                        (WS2812_LED_COUNT - 1U))), 1U);
    }
    RenderFrame();
}

void LED_Animation_Init(void)
{
    uint8_t i;

    random_state = 0xA57BU;
    mode = CIRNO_MODE_BREATH_ICY;
    mode_frame = 0U;
    general_counter = 0U;
    gaming_counter = 0U;
    twinkle_last_led = WS2812_LED_COUNT - 1U;
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        twinkle_value[i] = CIRNO_ICY_BASE;
        twinkle_hue[i] = CIRNO_ICY_HUE;
        twinkle_saturation[i] = 255U;
    }
    RenderFrame();
    next_frame_cycles = LED_ReadCycles();
}

void LED_Animation_Service(void)
{
    uint32_t now = LED_ReadCycles();

    if ((int32_t)(now - next_frame_cycles) < 0)
    {
        return;
    }
    AdvanceFrame();
    next_frame_cycles = LED_ReadCycles() + SystemCoreClock / 100U;
}
