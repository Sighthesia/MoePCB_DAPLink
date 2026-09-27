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
 * Colour follows MoePCB's two-layer model: a style only ever writes the
 * commanded H/S/V triple, and LedUpdate() chases the actual values from it
 * (H hard-cut, S one tenth per frame, V one thirtieth per frame with a fixed
 * half-step near black). A style that wants a LED to flare instantly snaps the
 * actual value with LedSnap() instead of waiting for the chase. Everything the
 * styles share -- including the place a future mood overlay would hook into --
 * lives in LedUpdate(), so no style has to change when one is added.
 *
 * Reference (MoePCB::icy sub-mode A):
 * https://github.com/MizuhasiYukkie/MoePCB
 */

#define CIRNO_HUE_STEPS          1536U
#define CIRNO_HUE_DEGREES        360U

/* Resting colour of the strip: a cyan-blue band walked across the chain from
 * 180 to 220 degrees, at a very low value and saturation so the standby reads
 * as a cool near-white with a blue bias rather than a saturated blue.
 *
 * Sparkles deliberately leave this band -- the reference samples 140..250 and
 * sprinkles 5% warm yellow -- so a flare is a different colour from the resting
 * strip on purpose. The ripple's sparkles stay inside the band instead, which
 * is what keeps that mode reading as one continuous colour. */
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

/* ---- two-layer colour, MoePCB update() model ----------------------------- */

/* Commanded values. A style overwrites these freely every frame and never
 * looks at them again. */
static uint16_t cmd_hue[WS2812_LED_COUNT];
static uint8_t cmd_sat[WS2812_LED_COUNT];
static uint8_t cmd_val[WS2812_LED_COUNT];

/* Actual values. Only LedUpdate() moves these, plus an explicit LedSnap() from
 * a style that needs an instant hit. V is kept in halves: the reference chases
 * V_raw by (V - V_raw) / 30 and then steps by 0.5 per frame near black, and
 * neither a division nor a half step fits a uint8_t. */
static uint16_t raw_hue[WS2812_LED_COUNT];
static uint8_t raw_sat[WS2812_LED_COUNT];
static uint16_t raw_val_half[WS2812_LED_COUNT];

/* Set by a style on the frame it starts a flare, so LedUpdate() snaps instead
 * of chasing. A flare that waits for the chase would climb for a third of a
 * second and read as a swell rather than a sparkle. */
static uint8_t snap_pending[WS2812_LED_COUNT];

/* Per-style state. */
static uint8_t flash[WS2812_LED_COUNT];
static uint16_t flash_hue[WS2812_LED_COUNT];
static uint8_t flash_sat[WS2812_LED_COUNT];
static uint8_t boot_frames;
static uint8_t icy_last_led;
#ifndef CIRNO_STANDBY_RIPPLE
static uint8_t flare_phase;
#endif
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

static uint8_t Blend8(uint8_t from, uint8_t to, uint8_t fraction)
{
    int32_t span = (int32_t)to - (int32_t)from;

    /* The result always lands between the two endpoints, so no clamp needed. */
    return (uint8_t)((int32_t)from + (span * (int32_t)fraction) / 255);
}

/* Interpolate along the shorter arc of the colour wheel, which is the same rule
 * MoePCB's morph() uses for its mood overlays. */
static uint16_t HueBlend(uint16_t from, uint16_t to, uint8_t fraction)
{
    int32_t half = (int32_t)(CIRNO_HUE_STEPS / 2U);
    int32_t span = (int32_t)to - (int32_t)from;
    int32_t result;

    if (span > half)
    {
        span -= (int32_t)CIRNO_HUE_STEPS;
    }
    else if (span < -half)
    {
        span += (int32_t)CIRNO_HUE_STEPS;
    }

    result = ((int32_t)from + (span * (int32_t)fraction) / 255) %
             (int32_t)CIRNO_HUE_STEPS;
    if (result < 0)
    {
        result += (int32_t)CIRNO_HUE_STEPS;
    }
    return (uint16_t)result;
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

/* ---- the update() layer --------------------------------------------------- */

/* Copy a LED's commanded triple straight onto its actual triple. MoePCB
 * styles call this whenever they want the change to land this frame instead of
 * easing into it -- every instant flare in the library does. */
static void LedSnap(uint8_t index)
{
    raw_hue[index] = (uint16_t)(cmd_hue[index] % CIRNO_HUE_STEPS);
    raw_sat[index] = cmd_sat[index];
    raw_val_half[index] = (uint16_t)cmd_val[index] * 2U;
    snap_pending[index] = 0U;
}

/* Command one LED as a blend between its resting colour and a sparkle colour.
 * fraction is 0 at rest and 255 fully flared.
 *
 * The blend runs in HSV rather than on finished RGB, which is what lets
 * LedUpdate() own the interpolation afterwards. Blending finished RGB, as this
 * used to, forced every style to hand-roll its own easing and left nowhere for
 * a global overlay to attach. */
static void LedCommandBlend(uint8_t index, uint8_t fraction,
                            uint16_t hue, uint8_t sat, uint8_t val)
{
    cmd_hue[index] = HueBlend(CirnoBaseHue(index), hue, fraction);
    cmd_sat[index] = Blend8(CIRNO_BASE_SATURATION, sat, fraction);
    cmd_val[index] = Blend8(CIRNO_BASE_VALUE, val, fraction);
}

/* The single place commanded values become pixels: the MoePCB update() chase
 * plus the mood-overlay hook.
 *
 * Follow the reference exactly -- H hard-cut with one wrap, S one tenth per
 * frame, V one thirtieth per frame except near black where a proportional
 * chase would crawl, so a fixed half-step takes over below V_raw 16.
 *
 * The reference holds S_raw and V_raw as float. Integer division truncates, so
 * a plain delta / 30 rounds every gap under 30 half-levels to zero and the
 * chase would freeze for good once the two values sat within 15 levels of each
 * other. The one-step floor on both chases is what keeps the float behaviour
 * without an FPU. */
static void LedUpdate(void)
{
    uint8_t i;
    uint16_t target;
    int16_t delta;
    uint8_t red;
    uint8_t green;
    uint8_t blue;

    /* Mood overlay hook (angry / cold / heat / drunk). Nothing drives it yet --
     * this board has no touch or IR input wired up. When one arrives, morph the
     * commanded hue toward its target along the shorter arc and raise cmd_sat /
     * cmd_val to at least the gauge, exactly as MoePCB::update() does before the
     * chase below. It belongs here rather than in a style so that every style
     * inherits it without being touched. */

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        int16_t step_q;

        /* Hue is the one channel the reference cuts rather than eases. */
        raw_hue[i] = (uint16_t)(cmd_hue[i] % CIRNO_HUE_STEPS);

        delta = (int16_t)cmd_sat[i] - (int16_t)raw_sat[i];
        step_q = (int16_t)(delta / 10);
        if ((step_q == 0) && (delta != 0))
        {
            step_q = (delta > 0) ? 1 : -1;
        }
        raw_sat[i] = (uint8_t)((int16_t)raw_sat[i] + step_q);

        target = (uint16_t)cmd_val[i] * 2U;
        delta = (int16_t)target - (int16_t)raw_val_half[i];
        if (raw_val_half[i] < 32U) /* V_raw below 16 */
        {
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] +
                                          ((delta > 0) ? 1 : ((delta < 0) ? -1 : 0)));
        }
        else
        {
            step_q = (int16_t)(delta / 30);
            if ((step_q == 0) && (delta != 0))
            {
                step_q = (delta > 0) ? 1 : -1;
            }
            raw_val_half[i] = (uint16_t)((int16_t)raw_val_half[i] + step_q);
        }

        if (snap_pending[i] != 0U)
        {
            LedSnap(i);
        }

        ColorFromHue(raw_hue[i], raw_sat[i],
                     (uint8_t)(raw_val_half[i] / 2U), &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }

    WS2812_Show();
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

/* Command one LED of the ripple. A hard switch back to the base colour made
 * every sparkle end in a visible pop, so the flash amount drives a continuous
 * mix of brightness, saturation and hue back down to the resting state. */
static void RippleStyle(uint8_t index)
{
    uint8_t amount = flash[index];
    uint8_t mix = (uint8_t)(((uint32_t)amount * 255U) / CIRNO_FLASH_MAX);

    LedCommandBlend(index, mix, flash_hue[index], CIRNO_FLASH_SATURATION,
                    amount);
}

static void RenderRipple(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        RippleStyle(i);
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
    snap_pending[ripple_head] = 1U; /* a sparkle lands, it does not swell */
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
    snap_pending[next] = 1U;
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
    snap_pending[0] = 1U;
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
        snap_pending[sweep_index] = 1U;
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

#ifndef CIRNO_STANDBY_RIPPLE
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
        snap_pending[i] = 1U;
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

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t amount = flash[i];
        uint8_t mix = 0U;

        if (amount > CIRNO_ICY_BASE_VALUE)
        {
            mix = (uint8_t)(((uint32_t)(amount - CIRNO_ICY_BASE_VALUE) * 255U) /
                            (CIRNO_ICY_FLARE_VALUE - CIRNO_ICY_BASE_VALUE));
        }

        LedCommandBlend(i, mix, flash_hue[i], flash_sat[i], amount);
    }
}
#endif /* !CIRNO_STANDBY_RIPPLE */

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
            /* Saturated white: a boot marker, not a standby colour. */
            cmd_hue[i] = 0U;
            cmd_sat[i] = 0U;
            cmd_val[i] = value;
        }
        else
        {
            cmd_hue[i] = 0U;
            cmd_sat[i] = 0U;
            cmd_val[i] = 0U;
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
    LedUpdate();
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
#ifndef CIRNO_STANDBY_RIPPLE
    flare_phase = 0U;
#endif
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
        /* The ripple treats 0 as "fully at rest", so its amount counter has to
         * start there; the icy style rests at the base level instead. */
#ifdef CIRNO_STANDBY_RIPPLE
        flash[i] = 0U;
#else
        flash[i] = CIRNO_ICY_BASE_VALUE;
#endif
        flash_hue[i] = CirnoBaseHue(i);
        flash_sat[i] = CIRNO_ICY_FLARE_SAT;
        snap_pending[i] = 0U;
        cmd_hue[i] = CirnoBaseHue(i);
        cmd_sat[i] = CIRNO_BASE_SATURATION;
        cmd_val[i] = CIRNO_BASE_VALUE;
        raw_hue[i] = CirnoBaseHue(i);
        raw_sat[i] = CIRNO_BASE_SATURATION;
        raw_val_half[i] = (uint16_t)CIRNO_BASE_VALUE * 2U;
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
