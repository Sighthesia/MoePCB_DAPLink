#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"

/* Standby reproduces KNMK-0002A_Cirduino_Basic pattern mode 0: every front LED
 * sits at the icy base level and a single randomly chosen LED flares to the
 * twinkle level, never the same one twice in a row.
 *
 * The previous Reimu-style walking ripple is still available: build with
 * -DCIRNO_STANDBY_RIPPLE to select it instead.
 *
 * Reference (MoePCB::icy sub-mode A):
 * https://github.com/MizuhasiYukkie/MoePCB
 */

#define CIRNO_HUE_STEPS          1536U
#define CIRNO_HUE_DEGREES        360U

/* Inherent colour of the strip: cyan-blue, held inside 180..220 degrees for
 * every state. The resting level keeps a low saturation so the standby reads
 * as a cool near-white with a blue bias rather than a saturated blue, matching
 * the MoePCB board's own look. Sparkles and the sweep reuse the same hue band
 * so nothing ever reads as a different colour. */
#define CIRNO_BASE_VALUE         3U
#define CIRNO_BASE_SATURATION    60U
#define CIRNO_BASE_HUE_DEG       180U
#define CIRNO_BASE_HUE_SPAN_DEG  40U

/* MoePCB::icy sub-mode A values: icy_twinkleTable[1] = 65, and a flare chance
 * of 1 in 200 rolled once per LED per frame (the reference invokes icy() in a
 * per-LED loop, so each LED gets its own roll).
 *
 * The base is the reference table's level-1 value of 10 lowered to
 * CIRNO_BASE_VALUE (about 1%) on purpose. Deriving it rather than repeating the
 * number keeps the flare amount counter's floor and the rendered resting
 * brightness locked together; when they drifted apart the fade ended on a
 * value nothing was actually drawing. */
#define CIRNO_ICY_BASE_VALUE     CIRNO_BASE_VALUE
#define CIRNO_ICY_FLARE_VALUE    65U
#define CIRNO_ICY_FLARE_SAT      255U
#define CIRNO_ICY_FLARE_ODDS     200U
#define CIRNO_ICY_HUE_MIN_DEG    140U
#define CIRNO_ICY_HUE_SPAN_DEG   110U
#define CIRNO_ICY_ACCENT_HUE_DEG 42U
#define CIRNO_ICY_ACCENT_SAT     180U
#define CIRNO_ICY_ACCENT_ODDS    5U /* 5% of 0..99 draws */

/* Sparkle ripple. */
#define CIRNO_FLASH_MIN          30U
#define CIRNO_FLASH_MAX          60U
#define CIRNO_FLASH_SATURATION   255U
#define CIRNO_EVENT_MIN_FRAMES   80U
#define CIRNO_EVENT_MAX_FRAMES   160U
#define CIRNO_RIPPLE_STEP_FRAMES 8U
#define CIRNO_RIPPLE_EVENTS      6U
#define CIRNO_SWEEP_HOLD_FRAMES  12U

/* Sparkles and the sweep fade out over three times the original duration:
 * the level drops by one every three frames instead of every frame. */
#define CIRNO_DECAY_STEPS       3U

/* Boot wipe: light each LED once in sequence. Without it the first sparkle is
 * seconds away (event_wait counts down at 100 fps) and the strip looks frozen
 * to anyone watching right after power-up. */
#define CIRNO_BOOT_FRAMES        (WS2812_LED_COUNT * 3U)
#define CIRNO_BOOT_VALUE         90U

#define CIRNO_FRAME_MS           10U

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

static uint16_t random_state;
static uint8_t flash[WS2812_LED_COUNT];
static uint16_t flash_hue[WS2812_LED_COUNT];
static uint8_t flash_sat[WS2812_LED_COUNT];
static uint8_t boot_frames;
static uint8_t icy_last_led;
static uint8_t flare_phase;
static uint32_t elapsed_ms;
static uint32_t next_frame_ms;

/* Shared by both standby modes: stretches a fade-out to CIRNO_DECAY_STEPS
 * times its linear length by gating the one-level-per-frame step. */
static uint8_t decay_phase;

#ifdef CIRNO_STANDBY_RIPPLE
static uint8_t event_wait;
static uint8_t ripple_head;
static uint8_t ripple_direction;
static uint8_t ripple_remaining;
static uint8_t ripple_wait;
static uint8_t ripple_events;
static uint8_t sweep_active;
static uint8_t sweep_index;
static uint8_t sweep_wait;
#endif

/* ---- frame pacing -------------------------------------------------------- */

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

/* ---- colour -------------------------------------------------------------- */

/* 16-bit maximal-length Fibonacci LFSR, taps x^16 + x^14 + x^13 + x^11 + 1
 * (measured period 65535, which is the theoretical maximum for 16 bits).
 *
 * The previous feedback, bit0 ^ bit1, was a two-tap shift register: its period
 * was 255 and its output range excluded 0 entirely, so every "random() % N == 0"
 * roll (the icy flare chance, the ripple event timer) was unsatisfiable and the
 * strip sat at its resting colour forever. */
/* 16-bit murmur3 finalizer.
 *
 * Fibonacci LFSR states are linearly related -- the next state is the current
 * one shifted left -- so consuming a variable number of draws per frame drags
 * the sample point along with the event rate. Measured on the icy roll: every
 * flare burned two extra draws for its hue, which pulled the hit density down
 * to 0.38% against an ideal 0.50%. Mixing the output restores it to 0.487%.
 *
 * Every step here is invertible (odd multiplies and right shifts), so this is a
 * bijection and the LFSR's full period survives. The one value it can never
 * produce is 0, which costs the 1-in-200 rolls a single candidate out of 327. */
static uint16_t MixRandom(uint16_t value)
{
    value ^= (uint16_t)(value >> 7U);
    value = (uint16_t)((uint32_t)value * 0x9E5BU);
    value ^= (uint16_t)(value >> 9U);
    value = (uint16_t)((uint32_t)value * 0x85E9U);
    value ^= (uint16_t)(value >> 8U);
    return value;
}

static uint16_t NextRandom(void)
{
    uint16_t feedback = (uint16_t)(((random_state >> 15U) ^
                                    (random_state >> 13U) ^
                                    (random_state >> 12U) ^
                                    (random_state >> 10U)) & 1U);

    random_state = (uint16_t)((random_state << 1U) | feedback);
    return MixRandom(random_state);
}

static uint16_t HueFromDegrees(uint32_t degrees)
{
    return (uint16_t)((degrees * CIRNO_HUE_STEPS) / CIRNO_HUE_DEGREES);
}

/* Inherent hue for a resting slot: spread across the cyan-blue band. */
static uint16_t CirnoBaseHue(uint8_t index)
{
    return HueFromDegrees(CIRNO_BASE_HUE_DEG +
                          ((uint32_t)index * CIRNO_BASE_HUE_SPAN_DEG) /
                              (WS2812_LED_COUNT - 1U));
}

/* Sparkles stay inside the same band so the strip never shifts off-colour. */
#ifdef CIRNO_STANDBY_RIPPLE
static uint16_t CirnoSparkleHue(void)
{
    return HueFromDegrees(CIRNO_BASE_HUE_DEG +
                          (NextRandom() % (CIRNO_BASE_HUE_SPAN_DEG + 1U)));
}
#endif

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

#ifdef CIRNO_STANDBY_RIPPLE
/* ---- ripple state machine (identical in structure to the Reimu branch) --- */

static void DecayFlash(void)
{
    uint8_t i;

    /* Step down one level every CIRNO_DECAY_STEPS frames, which stretches the
     * fade to exactly that multiple of its original length while keeping the
     * original linear ramp. */
    decay_phase = (uint8_t)((decay_phase + 1U) % CIRNO_DECAY_STEPS);
    if (decay_phase != 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (flash[i] > 0U)
        {
            --flash[i];
        }
    }
}

/* Blend a sparkle over the resting colour. A hard switch back to the base
 * colour made every sparkle end in a visible pop, so the flash amount drives a
 * continuous mix of both brightness and hue back down to the resting state. */
static void RenderSparkle(uint8_t index)
{
    uint8_t base_red;
    uint8_t base_green;
    uint8_t base_blue;
    uint8_t flash_red;
    uint8_t flash_green;
    uint8_t flash_blue;
    uint8_t amount = flash[index];
    uint8_t mix;
    int32_t span;

    if (amount == 0U)
    {
        ColorFromHue(CirnoBaseHue(index), CIRNO_BASE_SATURATION,
                     CIRNO_BASE_VALUE, &base_red, &base_green, &base_blue);
        WS2812_SetPixel(index, base_red, base_green, base_blue);
        return;
    }

    mix = (uint8_t)(((uint32_t)amount * 255U) / CIRNO_FLASH_MAX);

    ColorFromHue(CirnoBaseHue(index), CIRNO_BASE_SATURATION,
                 CIRNO_BASE_VALUE, &base_red, &base_green, &base_blue);
    ColorFromHue(flash_hue[index], CIRNO_FLASH_SATURATION, amount,
                 &flash_red, &flash_green, &flash_blue);

    span = (int32_t)flash_red - (int32_t)base_red;
    base_red = (uint8_t)((int32_t)base_red + (span * (int32_t)mix) / 255);
    span = (int32_t)flash_green - (int32_t)base_green;
    base_green = (uint8_t)((int32_t)base_green + (span * (int32_t)mix) / 255);
    span = (int32_t)flash_blue - (int32_t)base_blue;
    base_blue = (uint8_t)((int32_t)base_blue + (span * (int32_t)mix) / 255);

    WS2812_SetPixel(index, base_red, base_green, base_blue);
}

static void RenderRipple(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        RenderSparkle(i);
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
    /* Clockwise (increasing logical index) is the common case. */
    ripple_direction = ((value & 3U) == 0U) ? 0U : 1U;
    ripple_remaining = (uint8_t)(1U + ((value >> 3U) & 3U));
    flash[ripple_head] = RandomFlashValue((uint16_t)(value >> 5U));
    flash_hue[ripple_head] = CirnoSparkleHue() & 0x7FFU;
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
    flash_hue[next] = CirnoSparkleHue() & 0x7FFU;
    --ripple_remaining;
}

static void StartSweep(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = 0U;
    }
    /* Light the first slot immediately so the mode change has no blank frame. */
    flash[0] = RandomFlashValue(NextRandom());
    flash_hue[0] = CirnoBaseHue(0);
    sweep_index = 1U;
    sweep_wait = CIRNO_SWEEP_HOLD_FRAMES;
}

static void AdvanceSweep(uint16_t random_value)
{
    if (sweep_wait > 0U)
    {
        --sweep_wait;
        return;
    }

    /* Do NOT clear the other slots: DecayFlash already fades them out, which
     * gives the sweep the same soft recovery as a sparkle instead of a snap
     * back to the base colour. The result is a short comet trail. */
    if (sweep_index < WS2812_LED_COUNT)
    {
        flash[sweep_index] = RandomFlashValue(random_value);
        flash_hue[sweep_index] = CirnoBaseHue(sweep_index);
        ++sweep_index;
        sweep_wait = CIRNO_SWEEP_HOLD_FRAMES;
    }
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
#endif /* CIRNO_STANDBY_RIPPLE */

/* ---- icy standby (KNMK-0002A_Cirduino_Basic pattern mode 0) -------------- */

/* MoePCB ramps V_raw toward the commanded V every frame, so a flare rises and
 * falls smoothly without any explicit decay step. Here the amount counter
 * plays the part of V_raw: the resting LED holds the icy base, a flare jumps
 * straight to the twinkle level and then sinks back at a gated rate. */
static void AdvanceIcyMode(void)
{
    uint8_t i;

    /* Age every flare first. Stepping one level every CIRNO_DECAY_STEPS frames
     * instead of every frame stretches the recovery to about three times the
     * linear length, which is the smooth falloff the standby is supposed to
     * have. The reference's own V_raw chase takes roughly 2.6 s at 50 Hz. */
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if ((flash[i] > CIRNO_ICY_BASE_VALUE) && (decay_phase == 0U))
        {
            --flash[i];
        }
    }
    decay_phase = (uint8_t)((decay_phase + 1U) % CIRNO_DECAY_STEPS);

    /* One roll per LED, matching the reference's per-LED icy() loop: a single
     * roll for the whole frame made flares six times rarer than the original.
     *
     * The reference rolls once per frame at 50 Hz. This board runs at 100 Hz,
     * so the roll is gated to every other frame -- without that, the doubled
     * frame rate would double the flares per second as well, and a 3x slower
     * fade on top of that leaves the strip flaring almost permanently instead
     * of sitting dim between sparkles. Same constant, same per-second
     * appearance as the original. */
    flare_phase ^= 1U;
    if (flare_phase == 0U)
    {
        return;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if ((NextRandom() % CIRNO_ICY_FLARE_ODDS) != 0U)
        {
            continue;
        }
        if (i == icy_last_led)
        {
            continue; /* never flare the same LED twice in a row */
        }
        icy_last_led = (uint8_t)i;

        /* A LED that is still fading may be re-ignited, exactly as the
         * reference re-asserts V_raw. */
        flash[i] = CIRNO_ICY_FLARE_VALUE;
        if ((NextRandom() % 100U) < CIRNO_ICY_ACCENT_ODDS)
        {
            flash_hue[i] = HueFromDegrees(CIRNO_ICY_ACCENT_HUE_DEG);
            flash_sat[i] = CIRNO_ICY_ACCENT_SAT;
        }
        else
        {
            flash_hue[i] = HueFromDegrees(CIRNO_ICY_HUE_MIN_DEG +
                                          (NextRandom() %
                                           (CIRNO_ICY_HUE_SPAN_DEG + 1U)));
            flash_sat[i] = CIRNO_ICY_FLARE_SAT;
        }
    }
}

static void RenderIcyMode(void)
{
    uint8_t i;
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t amount;
    uint8_t mix;
    int32_t span;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        ColorFromHue(CirnoBaseHue(i), CIRNO_BASE_SATURATION,
                     CIRNO_BASE_VALUE, &red, &green, &blue);

        amount = flash[i];
        if (amount > CIRNO_ICY_BASE_VALUE)
        {
            uint8_t flash_red;
            uint8_t flash_green;
            uint8_t flash_blue;

            mix = (uint8_t)(((uint32_t)(amount - CIRNO_ICY_BASE_VALUE) * 255U) /
                            (CIRNO_ICY_FLARE_VALUE - CIRNO_ICY_BASE_VALUE));
            ColorFromHue(flash_hue[i], flash_sat[i], amount,
                         &flash_red, &flash_green, &flash_blue);
            span = (int32_t)flash_red - (int32_t)red;
            red = (uint8_t)((int32_t)red + (span * (int32_t)mix) / 255);
            span = (int32_t)flash_green - (int32_t)green;
            green = (uint8_t)((int32_t)green + (span * (int32_t)mix) / 255);
            span = (int32_t)flash_blue - (int32_t)blue;
            blue = (uint8_t)((int32_t)blue + (span * (int32_t)mix) / 255);
        }

        WS2812_SetPixel(i, red, green, blue);
    }
}

/* ---- rendering ----------------------------------------------------------- */

static void RenderBootWipe(void)
{
    uint8_t index = (uint8_t)(boot_frames / 3U);
    uint8_t phase = (uint8_t)(boot_frames % 3U);
    uint8_t i;
    uint8_t value = (phase == 2U) ? 0U : CIRNO_BOOT_VALUE;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        if (i == index)
        {
            WS2812_SetPixel(i, value, value, value);
        }
        else
        {
            WS2812_SetPixel(i, 0U, 0U, 0U);
        }
    }
}

static void RenderFrame(void)
{
    if (boot_frames < CIRNO_BOOT_FRAMES)
    {
        RenderBootWipe();
    }
#ifdef CIRNO_STANDBY_RIPPLE
    else
    {
        RenderRipple();
    }
#else
    else
    {
        RenderIcyMode();
    }
#endif
    WS2812_Show();
}

static void AdvanceFrame(void)
{
    if (boot_frames < CIRNO_BOOT_FRAMES)
    {
        ++boot_frames;
    }
#ifdef CIRNO_STANDBY_RIPPLE
    else
    {
        AdvanceRippleMode();
    }
#else
    else
    {
        AdvanceIcyMode();
    }
#endif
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
    boot_frames = 0U;
    decay_phase = 0U;
    icy_last_led = WS2812_LED_COUNT - 1U;
    flare_phase = 0U;
#ifdef CIRNO_STANDBY_RIPPLE
    event_wait = 4U; /* first sparkle lands almost immediately */
    ripple_head = 0U;
    ripple_direction = 1U;
    ripple_remaining = 0U;
    ripple_wait = CIRNO_RIPPLE_STEP_FRAMES;
    ripple_events = 0U;
    sweep_active = 0U;
    sweep_index = 0U;
    sweep_wait = 0U;
#endif
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        flash[i] = CIRNO_ICY_BASE_VALUE;
        flash_hue[i] = CirnoBaseHue(i);
        flash_sat[i] = CIRNO_ICY_FLARE_SAT;
    }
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
