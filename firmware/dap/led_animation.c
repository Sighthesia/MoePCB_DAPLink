#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"

/* Standby is the Reimu-branch sparkle ripple, re-targeted at the Cirno single
 * chain. Breath and gaming are kept as occasional interludes rather than the
 * main loop, because the Cirduino reference drives them from touch input and
 * that input is not wired up on this DAPLink build.
 *
 * The interludes follow the MoePCB Cirduino pattern vocabulary:
 * https://github.com/MizuhasiYukkie/MoePCB/blob/main/examples/KNMK-0002A_Cirduino_Basic/KNMK-0002A_Cirduino_Basic.ino
 */
#define CIRNO_MODE_RIPPLE  0U
#define CIRNO_MODE_BREATH  1U
#define CIRNO_MODE_GAMING  2U

#define CIRNO_HUE_STEPS          1536U
#define CIRNO_HUE_DEGREES        360U
#define CIRNO_ICY_HUE            ((190U * CIRNO_HUE_STEPS) / CIRNO_HUE_DEGREES)

/* Cirno MoePCB standby is blue: MoePCB::icy() twinkles at H = 140..250
 * (cyan through blue) with a 5% chance of a yellow accent. Keep the whole
 * standby inside that palette instead of spreading a full rainbow.
 * Reference: https://github.com/MizuhasiYukkie/MoePCB */
#define CIRNO_BASE_VALUE         15U
#define CIRNO_BASE_SATURATION    200U
#define CIRNO_BASE_HUE_DEG       186U
#define CIRNO_BASE_HUE_STEP_DEG  10U

/* Sparkle ripple. */
#define CIRNO_FLASH_MIN          30U
#define CIRNO_FLASH_MAX          60U
#define CIRNO_FLASH_SATURATION   235U
#define CIRNO_ICY_HUE_MIN_DEG    140U
#define CIRNO_ICY_HUE_MAX_DEG    250U
#define CIRNO_ICY_HUE_SPAN_DEG   (CIRNO_ICY_HUE_MAX_DEG - CIRNO_ICY_HUE_MIN_DEG)
#define CIRNO_ACCENT_HUE_DEG     42U
#define CIRNO_ACCENT_HUE_CHANCE  20U /* 5% of 0..99 draws */
#define CIRNO_ACCENT_SATURATION  180U
#define CIRNO_FLASH_DECAY        1U
#define CIRNO_EVENT_MIN_FRAMES   80U
#define CIRNO_EVENT_MAX_FRAMES   160U
#define CIRNO_RIPPLE_STEP_FRAMES 8U
#define CIRNO_RIPPLE_EVENTS      6U
#define CIRNO_RIPPLE_SEQUENCES   3U
#define CIRNO_SWEEP_HOLD_FRAMES  12U

/* MoePCB breath(): general_cnt/3 peaks at 84, so mirror that range. A faint
 * tint keeps the breathing LED inside the Cirno blue palette. */
#define CIRNO_BREATH_MAX         85U
#define CIRNO_BREATH_HUE_DEG     200U
#define CIRNO_BREATH_SATURATION  30U
#define CIRNO_ICY_BASE           10U
#define CIRNO_ICY_TWINKLE_MIN    40U
#define CIRNO_ICY_TWINKLE_MAX    65U

/* Gaming interlude: MoePCB::gaming() sweeps the full wheel, which would put
 * pink and red on a Cirno board. Restrict the sweep to cyan..violet. */
#define CIRNO_GAMING_VALUE       65U
#define CIRNO_GAMING_HUE_BASE_DEG 170U
#define CIRNO_GAMING_HUE_SPAN_DEG 100U

/* How long each interlude runs before the ripple resumes. */
#define CIRNO_INTERLUDE_FRAMES   1500U

/* Boot wipe: light each LED once in sequence at a visible level. Without it the
 * first sparkle is ~8 s away (event_wait counts down at 10 fps) and the strip
 * looks frozen to anyone watching right after power-up. */
#define CIRNO_BOOT_FRAMES        (WS2812_LED_COUNT * 3U)
#define CIRNO_BOOT_VALUE         90U

static uint16_t random_state;
static uint8_t mode;
static uint16_t mode_frame;
static uint8_t boot_frames;

static uint8_t flash[WS2812_LED_COUNT];
static uint16_t flash_hue[WS2812_LED_COUNT];
static uint8_t event_wait;
static uint8_t ripple_head;
static uint8_t ripple_direction;
static uint8_t ripple_remaining;
static uint8_t ripple_wait;
static uint8_t ripple_events;
static uint8_t ripple_sequences;
static uint8_t sweep_active;
static uint8_t sweep_index;
static uint8_t sweep_wait;

static uint8_t general_counter;
static uint8_t gaming_counter;
static uint8_t twinkle_value[WS2812_LED_COUNT];
static uint16_t twinkle_hue[WS2812_LED_COUNT];
static uint8_t twinkle_saturation[WS2812_LED_COUNT];
static uint8_t twinkle_last_led;

/* Frame pacing. SysTick is used instead of the rdcycle performance counter:
 * rdcycle reads back a constant on this part, which pinned the animation to a
 * single frame. SysTick is already relied upon by Delay_Us() in the USB
 * driver, so it is a proven timebase here. */
static uint32_t elapsed_ms;
static uint32_t next_frame_ms;

#define CIRNO_FRAME_MS  10U

/* Chain position survey: light selected physical slots at full white. A slot
 * that stays dark is a hardware fault rather than a mapping problem.
 * Build with -DCIRNO_LED_DIAG to enable; never ship this mode. Define
 * CIRNO_LED_DIAG_SLOTS as a comma-free list of physical indices to override the
 * default survey, e.g. -DCIRNO_LED_DIAG_SLOTS=0 for a single-LED test. */
#ifdef CIRNO_LED_DIAG
#ifdef CIRNO_LED_DIAG_SLOTS
static const uint8_t cirno_diag_slots[] = { CIRNO_LED_DIAG_SLOTS };
#else
static const uint8_t cirno_diag_slots[] = { 0U, 2U, 5U };
#endif
#endif

/* WCH's QingKe V4 SysTick (STK_CTLR, bit 3 = STRE) must have auto-reload
 * enabled. With STRE = 0 the up-counter keeps counting past CMP instead of
 * wrapping to 0, so CNTIF latches exactly once and any poll-based timebase
 * stalls on its first frame. Rewriting CMP does not restart a counter that is
 * already running; only STK_CTLR bit 5 (INIT) reloads CNT.
 * Evidence: the SDK's RT-Thread, FreeRTOS and LiteOS-m ports all use
 * CTLR = 0xF (STRE | STCLK | STIE | STE) and their tick handlers only clear
 * SR, never rewrite CMP. SDK reference:
 * https://github.com/openwch/ch32v20x
 * Register reference: QingKe V4 Microprocessor Manual, System Timer chapter.
 */
#define CIRNO_SYSTICK_STRE   (1U << 3)
#define CIRNO_SYSTICK_STE    (1U << 0)

/* STK_CTLR bit 2 (STCLK) is 0, so the timebase is HCLK/8: 12 MHz at 96 MHz. */
#define CIRNO_TICKS_PER_MS  (SystemCoreClock / 8000U)

static void LED_TickStart(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = CIRNO_TICKS_PER_MS - 1U;
    SysTick->CTLR = CIRNO_SYSTICK_STRE | CIRNO_SYSTICK_STE;
}

/* Count 1 ms ticks by polling the SysTick overflow flag. The main loop spins
 * far faster than 1 ms, so no tick is missed in practice; a missed tick only
 * makes the animation run slower, never stall it. */
static uint32_t LED_Millis(void)
{
    /* Delay_Us() in the USB driver reprograms and then disables SysTick, so
     * re-arm whenever it left the counter stopped. */
    if ((SysTick->CTLR & CIRNO_SYSTICK_STE) == 0U)
    {
        LED_TickStart();
    }
    if ((SysTick->SR & 1U) != 0U)
    {
        SysTick->SR = 0; /* STK_SR.CNTIF is cleared by writing 0 */
        ++elapsed_ms;
    }
    return elapsed_ms;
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

static uint16_t HueFromDegrees(uint32_t degrees)
{
    return (uint16_t)((degrees * CIRNO_HUE_STEPS) / CIRNO_HUE_DEGREES);
}

/* Standby base hue: a narrow band of blue that deepens along the chain. */
static uint16_t CirnoBaseHue(uint8_t index)
{
    return HueFromDegrees(CIRNO_BASE_HUE_DEG +
                          (uint32_t)index * CIRNO_BASE_HUE_STEP_DEG);
}

/* MoePCB::icy() sparkle hue: mostly cyan-blue, rarely a yellow accent. */
static uint16_t NextIcyHue(void)
{
    uint16_t value = NextRandom();

    if ((value % 100U) < CIRNO_ACCENT_HUE_CHANCE)
    {
        return HueFromDegrees(CIRNO_ACCENT_HUE_DEG);
    }
    return HueFromDegrees(CIRNO_ICY_HUE_MIN_DEG +
                          (NextRandom() % (CIRNO_ICY_HUE_SPAN_DEG + 1U)));
}

/* ---- sparkle ripple (Reimu standby) -------------------------------------- */

static void DecayFlash(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = (flash[i] > CIRNO_FLASH_DECAY) ?
                   (uint8_t)(flash[i] - CIRNO_FLASH_DECAY) : 0U;
    }
}

static void RenderRipple(void)
{
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        ColorFromHue(flash[i] == 0U ? CirnoBaseHue(i) : flash_hue[i],
                     flash[i] == 0U ? CIRNO_BASE_SATURATION :
                                      CIRNO_FLASH_SATURATION,
                     flash[i] == 0U ? CIRNO_BASE_VALUE : flash[i],
                     &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }
}

static uint8_t RandomFlashValue(uint16_t value)
{
    return (uint8_t)(CIRNO_FLASH_MIN +
                     (value % (CIRNO_FLASH_MAX - CIRNO_FLASH_MIN + 1U)));
}

static void StartRipple(void)
{
    uint16_t value = NextRandom();

    ripple_head = (uint8_t)(value % WS2812_LED_COUNT);
    /* Counterclockwise (increasing index) is the common case. */
    ripple_direction = ((value & 3U) == 0U) ? 0U : 1U;
    ripple_remaining = (uint8_t)(1U + ((value >> 3U) & 3U));
    flash[ripple_head] = RandomFlashValue((uint16_t)(value >> 5U));
    flash_hue[ripple_head] = NextIcyHue();
}

static void AdvanceRipple(uint16_t random_value)
{
    uint8_t next = ripple_head;

    if (ripple_remaining == 0U)
    {
        return;
    }

    if (ripple_direction != 0U)
    {
        if (next + 1U >= WS2812_LED_COUNT)
        {
            ripple_remaining = 0U;
            return;
        }
        ++next;
    }
    else
    {
        if (next == 0U)
        {
            ripple_remaining = 0U;
            return;
        }
        --next;
    }

    ripple_head = next;
    flash[next] = RandomFlashValue(random_value);
    flash_hue[next] = NextIcyHue();
    --ripple_remaining;
}

static void StartSweep(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = 0U;
    }
    sweep_index = 0U;
    sweep_wait = 0U;
}

static void AdvanceSweep(uint16_t random_value)
{
    uint8_t i;

    if (sweep_wait > 0U)
    {
        --sweep_wait;
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = 0U;
    }
    if (sweep_index < WS2812_LED_COUNT)
    {
        flash[sweep_index] = RandomFlashValue(random_value);
        flash_hue[sweep_index] = CirnoBaseHue(sweep_index);
        ++sweep_index;
        sweep_wait = CIRNO_SWEEP_HOLD_FRAMES;
    }
}

static void ResetInterludeState(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        twinkle_value[i] = CIRNO_ICY_BASE;
        twinkle_hue[i] = CIRNO_ICY_HUE;
        twinkle_saturation[i] = 255U;
    }
    twinkle_last_led = WS2812_LED_COUNT - 1U;
}

static void AdvanceRippleMode(void)
{
    DecayFlash();

    if (sweep_active != 0U)
    {
        AdvanceSweep(NextRandom());
        if (sweep_index >= WS2812_LED_COUNT && sweep_wait == 0U)
        {
            sweep_active = 0U;
            ripple_events = 0U;
            event_wait = CIRNO_EVENT_MIN_FRAMES;
            ++ripple_sequences;
            if (ripple_sequences >= CIRNO_RIPPLE_SEQUENCES)
            {
                ripple_sequences = 0U;
                mode = CIRNO_MODE_BREATH;
                mode_frame = 0U;
                ResetInterludeState();
            }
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
            AdvanceRipple(NextRandom());
            ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
        }
    }
    else if (event_wait > 0U)
    {
        --event_wait;
    }
    else if (ripple_events >= CIRNO_RIPPLE_EVENTS)
    {
        sweep_active = 1U;
        StartSweep();
    }
    else
    {
        StartRipple();
        ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
        ++ripple_events;
        event_wait = (uint8_t)(CIRNO_EVENT_MIN_FRAMES +
                              (NextRandom() %
                               (CIRNO_EVENT_MAX_FRAMES -
                                CIRNO_EVENT_MIN_FRAMES + 1U)));
    }
}

/* ---- MoePCB interludes ---------------------------------------------------- */

static uint8_t Triangular(uint8_t value)
{
    return (value < 128U) ? value : (uint8_t)(255U - value);
}

static uint8_t IcyBrightness(uint8_t index)
{
    return (twinkle_value[index] > CIRNO_ICY_BASE) ?
           twinkle_value[index] : CIRNO_ICY_BASE;
}

static void StartIcyTwinkle(uint8_t index)
{
    uint16_t random_value = NextRandom();

    if (index == twinkle_last_led)
    {
        return;
    }

    twinkle_value[index] = (uint8_t)(CIRNO_ICY_TWINKLE_MIN +
                                     (random_value %
                                      (CIRNO_ICY_TWINKLE_MAX -
                                       CIRNO_ICY_TWINKLE_MIN + 1U)));

    random_value = NextRandom();
    if ((random_value % 100U) < 95U)
    {
        twinkle_hue[index] = (uint16_t)(((140U + (random_value % 111U)) *
                                         CIRNO_HUE_STEPS) /
                                        CIRNO_HUE_DEGREES);
        twinkle_saturation[index] = (uint8_t)(210U + (NextRandom() % 46U));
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

static void RenderBreath(void)
{
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t breath_value = (uint8_t)((uint16_t)Triangular(general_counter) *
                                     CIRNO_BREATH_MAX / 127U);

    ColorFromHue(HueFromDegrees(CIRNO_BREATH_HUE_DEG), CIRNO_BREATH_SATURATION,
                 breath_value, &red, &green, &blue);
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
        uint16_t hue = HueFromDegrees(CIRNO_GAMING_HUE_BASE_DEG +
                                      ((uint32_t)phase_counter *
                                       CIRNO_GAMING_HUE_SPAN_DEG) / 255U);

        ColorFromHue(hue, 255U, CIRNO_GAMING_VALUE, &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }
}

static void AdvanceInterludeMode(void)
{
    ++general_counter;
    gaming_counter = (uint8_t)(gaming_counter + 6U);

    if (mode_frame < CIRNO_INTERLUDE_FRAMES)
    {
        ++mode_frame;
    }
    else
    {
        mode_frame = 0U;
        mode = (mode == CIRNO_MODE_BREATH) ? CIRNO_MODE_GAMING :
                                               CIRNO_MODE_RIPPLE;
        ripple_sequences = 0U;
        event_wait = CIRNO_EVENT_MIN_FRAMES;
        ResetInterludeState();
    }

    DecayIcyTwinkles();
    if (mode == CIRNO_MODE_BREATH && (NextRandom() % 200U) == 0U)
    {
        StartIcyTwinkle((uint8_t)(1U + (NextRandom() %
                                        (WS2812_LED_COUNT - 1U))));
    }
    else if (mode == CIRNO_MODE_GAMING && (NextRandom() % 50U) == 0U)
    {
        StartIcyTwinkle((uint8_t)(1U + (NextRandom() %
                                        (WS2812_LED_COUNT - 1U))));
    }
}

static void RenderBootWipe(void)
{
    uint8_t index = (uint8_t)(boot_frames / 3U);
    uint8_t phase = (uint8_t)(boot_frames % 3U);
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t value = (phase == 2U) ? 0U : CIRNO_BOOT_VALUE;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (i == index)
        {
            red = value;
            green = value;
            blue = value;
        }
        else
        {
            red = 0U;
            green = 0U;
            blue = 0U;
        }
        WS2812_SetPixel(i, red, green, blue);
    }
}

static void RenderFrame(void)
{
    if (boot_frames < CIRNO_BOOT_FRAMES)
    {
        RenderBootWipe();
    }
    else if (mode == CIRNO_MODE_RIPPLE)
    {
        RenderRipple();
    }
    else if (mode == CIRNO_MODE_BREATH)
    {
        RenderBreath();
    }
    else
    {
        RenderGaming();
    }
    WS2812_Show();
}

static void AdvanceFrame(void)
{
    if (boot_frames < CIRNO_BOOT_FRAMES)
    {
        ++boot_frames;
    }
    else if (mode == CIRNO_MODE_RIPPLE)
    {
        AdvanceRippleMode();
    }
    else
    {
        AdvanceInterludeMode();
    }
    RenderFrame();
}

void LED_Animation_Init(void)
{
    uint8_t i;

#ifdef CIRNO_LED_DIAG
    WS2812_Clear();
    for (i = 0U; i < (uint8_t)(sizeof(cirno_diag_slots) /
                               sizeof(cirno_diag_slots[0])); ++i)
    {
        /* Full white on each surveyed slot: a slot that stays dark is a
         * hardware fault, not a mapping or brightness question. */
        WS2812_SetPhysicalPixel(cirno_diag_slots[i], 255U, 255U, 255U);
    }
    WS2812_Show();
    elapsed_ms = 0U;
    next_frame_ms = CIRNO_FRAME_MS;
    LED_TickStart();
    return;
#else
    random_state = 0xA57BU;
    mode = CIRNO_MODE_RIPPLE;
    mode_frame = 0U;
    boot_frames = 0U;
    /* First sparkle lands almost immediately instead of after event_wait. */
    event_wait = 4U;
    ripple_head = 0U;
    ripple_direction = 1U;
    ripple_remaining = 0U;
    ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
    ripple_events = 0U;
    ripple_sequences = 0U;
    sweep_active = 0U;
    sweep_index = 0U;
    sweep_wait = 0U;
    general_counter = 0U;
    gaming_counter = 0U;
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = 0U;
        flash_hue[i] = CirnoBaseHue(i);
    }
    ResetInterludeState();
    RenderFrame();
    elapsed_ms = 0U;
    next_frame_ms = CIRNO_FRAME_MS;
    LED_TickStart();
#endif
}

void LED_Animation_Service(void)
{
    if ((int32_t)(LED_Millis() - next_frame_ms) < 0)
    {
        return;
    }
    next_frame_ms += CIRNO_FRAME_MS;

#ifdef CIRNO_LED_DIAG
    /* Steady survey output: resend so the LEDs never latch a stale frame.
     * Referencing the state machine keeps it compiled and warning-free. */
    (void)AdvanceFrame;
    WS2812_Show();
#else
    AdvanceFrame();
#endif
}
