/* touch_selftest_main.c - power-up capacitive touch readout, no host involved
 *
 * Answers one question on the bench: is a pad not responding because the
 * hardware is wrong, or because TOUCH_THRESHOLD is simply set too high for
 * this board? Those two look identical from the outside -- the firmware never
 * fires an LED action -- so this image removes the host from the picture
 * entirely, the same way swd_selftest_main.c does for the SWD pads: no USB, no
 * hidraw, no CMSIS-DAP request from a PC, no activity override fighting the
 * display for the strip. The only variables left are the copper, the fingers
 * and the threshold.
 *
 * It exists because TOUCH_THRESHOLD is the one number in this firmware that
 * cannot be derived from a datasheet. ADCTouch's reading is a charge-sharing
 * ratio between the pad and the ADC's sample-and-hold capacitor, so how far it
 * moves depends on how big the copper is, how long the trace runs, what the
 * pull-up really is and whether the probe is lying on a desk or in a hand. The
 * reference board needed its own calibration for exactly this reason.
 *
 * See firmware/tools/TOUCH_SELFTEST.md for how to flash it, how to read the
 * bar and how to turn a reading back into a TOUCH_THRESHOLD.
 *
 * ---------------------------------------------------------------------------
 * Why this file may drive the strip on its own
 * ---------------------------------------------------------------------------
 * The rest of the firmware keeps WS2812_Show() in exactly one place,
 * LedUpdate() at the end of the frame, so that no style can write a colour
 * buffer while the send is in flight. That rule exists to protect the
 * animation module from itself, and it is honoured everywhere it applies:
 * nothing in this image links led_animation.c at all, so there is no shared
 * colour buffer, no shared frame clock and no shared state to corrupt. What
 * remains is the send function itself, which is a bare RISC-V bit-banger and
 * is entirely reusable -- ws2812.c is built into this image unchanged, and the
 * mstatus rule from the pitfall list still holds because this file never adds
 * a CSR access near a send.
 *
 * The same reasoning covers the SysTick. LED_TickStart()'s STRE bit is
 * untouchable, so the frame pacing here is a plain Delay_Us() call from
 * dap_util.c instead of a second timebase. Delay_Us() reprograms and then
 * disables SysTick, which would be a bug next to the animation module and is
 * harmless here precisely because the animation module is not in the image.
 *
 * The three measurement accessors are called for real, which is the point of
 * the whole exercise: without an image that prints them they would be dead
 * code that --gc-sections discards, and the threshold would stay untunable.
 *
 * Touch input (ADCTouch charge sharing, ported):
 *   ADCTouch, martin2250, public domain
 *   https://github.com/martin2250/ADCTouch
 *   ADCTouchSensor, arpruss, MIT -- the STM32 recipe this board follows
 *   https://github.com/arpruss/adctouchsensor
 *   MoePCB, MIT, Copyright 2023 Mizuhasi Yukkie -- the read/offset/threshold
 *   scheme and the touch semantics
 *   https://github.com/MizuhasiYukkie/MoePCB
 *   CH32V20x SDK, fixed revision baef0054
 *   https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"
#include "ws2812.h"
#include "backlight.h"
#include "touch_input.h"

/* SysTick-based microsecond delay from firmware/dap/dap_util.c. */
void Delay_Us(uint32_t n);

/* ---- frame pacing --------------------------------------------------------- */

/* One display frame. Slow enough to read a number off six LEDs, fast enough
 * that a 100 ms tap cannot slip between frames. */
#define TOUCH_SELFTEST_FRAME_US 100000U

/* Frames of silence before the display stops believing a delta. The gauge is
 * a peak-hold with a release, not an instantaneous reading: a finger that
 * lands for 80 ms would otherwise be missed entirely, and the whole exercise
 * is reading a peak. */
#define TOUCH_SELFTEST_PEAK_HOLD_FRAMES 20U

/* Startup: how long the baseline sweep runs before the display settles onto
 * the live delta view. The baseline never changes after power-up, so showing
 * it once at the start is enough -- paging it forever would only compete with
 * the delta, which is the number that actually has to be read. Thirty frames
 * is three seconds, ten per pad, and TOUCH_SELFTEST_BASELINE_SWEEP_FRAMES has
 * to stay a multiple of TOUCH_PAD_COUNT so each pad gets a whole second. */
#define TOUCH_SELFTEST_BASELINE_SWEEP_FRAMES 30U

/* Per-pad duration of the sweep, in frames. */
#define TOUCH_SELFTEST_SWEEP_FRAMES_PER_PAD \
    (TOUCH_SELFTEST_BASELINE_SWEEP_FRAMES / TOUCH_PAD_COUNT)

/* Backlight polarity test at power-up, in frames (100 ms each): 1 s of the
 * "off" level, 1 s of the "on" level, twice. See TOUCH_SELFTEST.md. */
#define TOUCH_SELFTEST_POLARITY_STEP_FRAMES 10U
#define TOUCH_SELFTEST_POLARITY_STEPS 4U

/* -DTOUCH_SELFTEST_FROZEN_BASELINE holds each pad for five seconds instead of
 * one, cycling forever. Long enough to photograph or write down. */
#define TOUCH_SELFTEST_FROZEN_FRAMES 50U

/* -DTOUCH_SELFTEST_PER_PAD: live view, but one pad at a time in a fixed cycle
 * instead of "whichever delta is largest". The max view is unreadable exactly
 * when it matters most: while a press on one pad also lifts a neighbour, the
 * winner flips every frame and the hue flickers, so neither pad's number can be
 * read. Here each pad keeps its own peak-hold and the cycle shows them in turn
 * (2 s each, skirt -> chest -> head), so one continuous press yields all three
 * numbers in a known order. */
#define TOUCH_SELFTEST_PER_PAD_FRAMES 20U

/* ---- encoding ------------------------------------------------------------- */

/* The six LEDs are ONE bar carrying one 12-bit number, two bits per LED, in
 * base 4. That is not an arbitrary choice: 4^6 is exactly 4096, which is
 * exactly the ADC's full scale, so every reading the hardware can produce has
 * its own display state and the mapping never rounds.
 *
 * LED i carries weight 4^i, LED 0 = 1, LED 5 = 1024. The bar therefore grows
 * from LED 0 rightward along the chain, and LED 0 is logical pixel 0, which on
 * this board is the FOURTH device in the chain (LED5, the upper-right corner).
 *
 * A LED's two bits are brightness steps, chosen to be told apart at a glance
 * rather than merely to be linear: off, a quarter, two thirds, full. */
static const uint8_t touch_selftest_level[4] = { 0U, 64U, 170U, 255U };

/* Pad hue. Identity has to be readable without counting, and hue is the one
 * channel free here -- the bar is spending the value channel on the number.
 * Skirt blue, chest red, head green, matching the parts of the body they sit
 * on and matching the pad order in the table. */
#define TOUCH_SELFTEST_HUE_SKIRT 240U
#define TOUCH_SELFTEST_HUE_CHEST   0U
#define TOUCH_SELFTEST_HUE_HEAD  120U

/* Hue shift applied to the baseline sweep, so the one-time baseline readout
 * can never be mistaken for the live delta that follows it. Magenta is not
 * any pad's colour. */
#define TOUCH_SELFTEST_BASELINE_HUE 300U

/* Full-scale marker: a delta at or above this is "the pad moved as far as this
 * display can show". The reference board sits near 100..400 with a 10-bit
 * ADC, so on a 12-bit one a healthy finger lands well inside this. Anything
 * pinned here is a threshold that is too low, not a pad that is too
 * sensitive. */
#define TOUCH_SELFTEST_DELTA_FULL_SCALE 2048U

/* A raw reading at or above this is against the supply rail, not a pad. See
 * touch_selftest_is_railed(). */
#define TOUCH_SELFTEST_RAIL_LOW 4000U

static uint16_t touch_selftest_hue_of(uint8_t pad)
{
    switch (pad)
    {
        case TOUCH_PAD_CHEST:
            return TOUCH_SELFTEST_HUE_CHEST;
        case TOUCH_PAD_HEAD:
            return TOUCH_SELFTEST_HUE_HEAD;
        default:
            return TOUCH_SELFTEST_HUE_SKIRT;
    }
}

/* Full-saturation HSV to RGB, integer only. This is deliberately its own small
 * function rather than a copy of the animation module's ColorFromHue(): that
 * one is static inside led_animation.c, which this image does not link, and
 * pulling the animation module in just to convert a colour would hand the
 * frame clock and the colour buffer back to a module that has no business
 * driving a diagnostic display. Saturation is fixed at 255 and value carries
 * the bar, which is all the encoding above needs. */
static void touch_selftest_rgb(uint16_t hue, uint8_t value, uint8_t *red,
                               uint8_t *green, uint8_t *blue)
{
    uint16_t sector = (uint16_t)((hue * 6U) / 360U);
    uint16_t step = (uint16_t)((hue * 6U) % 360U);
    uint16_t rising = (uint16_t)(((uint32_t)value * step) / 360U);
    uint16_t falling = (uint16_t)(value - rising);

    switch (sector)
    {
        case 0U:
            *red = value;   *green = (uint8_t)rising;  *blue = 0U;
            break;
        case 1U:
            *red = (uint8_t)falling; *green = value;    *blue = 0U;
            break;
        case 2U:
            *red = 0U;      *green = value;            *blue = (uint8_t)rising;
            break;
        case 3U:
            *red = 0U;      *green = (uint8_t)falling; *blue = value;
            break;
        case 4U:
            *red = (uint8_t)rising;  *green = 0U;      *blue = value;
            break;
        default:
            *red = value;   *green = 0U;               *blue = (uint8_t)falling;
            break;
    }
}

/* One 12-bit number across all six LEDs. Higher bits are clamped rather than
 * wrapped: a delta of 5000 must not wrap round to a small number and read as
 * "barely responding", which is the one way a saturation indicator could lie
 * to the person calibrating it. */
static void touch_selftest_show(uint16_t value, uint16_t hue)
{
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t i;

    if (value > 4095U)
    {
        value = 4095U;
    }

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t level = (uint8_t)((value >> (2U * i)) & 3U);
        uint8_t brightness = touch_selftest_level[level];

        touch_selftest_rgb(hue, brightness, &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }

    WS2812_Show();
}

/* "This channel is not measuring a pad" -- alternating lit and dark.
 *
 * A copper pad that is shorted to a rail, or a pad whose trace is open, does
 * not read a small delta, it reads a pinned one: the sample-and-hold capacitor
 * shares against nothing and the conversion sits at 0 or at full scale. Its
 * delta then reads a rock-steady zero, which is exactly what an untouched pad
 * reads, and no threshold can tell those two apart. So the rail case gets its
 * own signature instead of a bar.
 *
 * Alternating is chosen because a bar is monotone from one end, so "lit, dark,
 * lit, dark" cannot be mistaken for any number -- including 0, which is all
 * dark. */
static void touch_selftest_show_railed(uint16_t hue)
{
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        uint8_t brightness = ((i & 1U) == 0U) ? touch_selftest_level[3]
                                             : touch_selftest_level[0];

        touch_selftest_rgb(hue, brightness, &red, &green, &blue);
        WS2812_SetPixel(i, red, green, blue);
    }

    WS2812_Show();
}

/* A reading sitting on a supply rail is not a pad measurement. Both ends are
 * checked, and the window is wide because a real pad never gets near either
 * one: the sample-and-hold capacitor divides against the pad's own
 * capacitance, so an honest reading lands in the middle of the range. */
static uint8_t touch_selftest_is_railed(uint16_t raw)
{
    if ((raw == 0U) || (raw >= TOUCH_SELFTEST_RAIL_LOW))
    {
        return 1U;
    }
    return 0U;
}

static void touch_selftest_blank(void)
{
    WS2812_Clear();
    WS2812_Show();
}

/* ---- backlight polarity test ----------------------------------------------- */

/* The cirno netlist lists the backlight as a single-pin net (`LED ; U2.22`,
 * U2.22 being PA6) with no LED component anywhere in the parts list, so which
 * level lights it cannot be read off the netlist. Rather than guess, this
 * drives PA6 through Backlight_Set() in a fixed, documented pattern and lets
 * the person looking at the board read the answer off it -- and because it
 * goes through the real driver, what is being tested is the shipped code path
 * rather than a private register poke in this file.
 *
 * Frames 0..9   Backlight_Set(0)   the "off" level for this build
 * Frames 10..19 Backlight_Set(1)   the "on" level for this build
 * Frames 20..29 Backlight_Set(0)
 * Frames 30..39 Backlight_Set(1)
 *
 * Lit during the first or third block means the board is active low and the
 * build is already right. Lit during the second or fourth means it is active
 * high and -DCIRNO_BACKLIGHT_ACTIVE_HIGH=1 has to be added. If nothing lights
 * in any block there is no LED on PA6 to calibrate. */
static void touch_selftest_polarity_test(void)
{
    uint8_t step;

    for (step = 0U; step < TOUCH_SELFTEST_POLARITY_STEPS; ++step)
    {
        uint8_t frame;

        Backlight_Set((uint8_t)(step & 1U));
        for (frame = 0U; frame < TOUCH_SELFTEST_POLARITY_STEP_FRAMES; ++frame)
        {
            touch_selftest_blank();
            Delay_Us(TOUCH_SELFTEST_FRAME_US);
        }
    }

    /* The backlight has done its job; leave it off so it cannot be mistaken
     * for part of the readout. */
    Backlight_Set(0U);
}

/* ---- the peak-hold gauge -------------------------------------------------- */

/* Holds the largest delta seen in the last TOUCH_SELFTEST_PEAK_HOLD_FRAMES
 * frames, then releases it gradually rather than snapping to zero, so a finger
 * that lifts does not make the number jump and become hard to read.
 *
 * The release is a shift plus a one-step floor: a bare "held / 4" would
 * truncate to zero the moment held fell below 4 and stall there, so the - 1
 * keeps it moving all the way down. That is the same one-step-floor trick the
 * animation module's integer chase uses to stand in for a float, and the shift
 * is there instead of a division because there is no FPU. */
/* The bar shows |delta|, not delta. The head pad answers a firm press with a
 * negative delta (TOUCH_POLARITY_EITHER in touch_input.c), so a signed gauge
 * would stay dark exactly on the pad this image exists to diagnose. The sign
 * itself is only readable in touch-telemetry; magnitude is what a threshold is
 * fitted to, so that is what belongs on the bar. */
static int32_t touch_selftest_magnitude(uint8_t pad)
{
    int32_t delta = Touch_Input_Delta(pad);

    return (delta < 0) ? -delta : delta;
}

static void touch_selftest_gauge(int32_t delta, uint16_t *held,
                                 uint8_t *age)
{
    if (delta > 0)
    {
        *held = (delta >= 4095) ? 4095U : (uint16_t)delta;
        *age = 0U;
    }
    else if (*age < TOUCH_SELFTEST_PEAK_HOLD_FRAMES)
    {
        ++(*age);
    }
    else if (*held != 0U)
    {
        /* The one-step floor has to be a floor, not a subtraction: at held 0..3
         * the shift already gives 0, and "0 - 1" wraps to 65535 in uint16_t and
         * would pin the bar at full scale for the rest of the session. */
        *held = (uint16_t)(*held >> 2U);
        if (*held != 0U)
        {
            --(*held);
        }
    }
}

/* ---- main ----------------------------------------------------------------- */

int main(void)
{
    uint8_t pad;
    uint16_t shown;
    uint8_t sweep;
    uint8_t remaining;
#ifndef TOUCH_SELFTEST_PER_PAD
    uint8_t frame;
    uint16_t held;
    uint8_t age;
#endif
#ifdef TOUCH_SELFTEST_PER_PAD
    uint16_t held_pad[TOUCH_PAD_COUNT];
    uint8_t age_pad[TOUCH_PAD_COUNT];
    uint32_t pad_frame;
    uint8_t i;
#endif
#ifdef TOUCH_SELFTEST_FROZEN_BASELINE
    /* frozen counts 0..TOUCH_PAD_COUNT-1 as the pad on screen, and
     * TOUCH_PAD_COUNT as "the startup sweep has not handed over yet". The
     * sentinel is needed because pad 0 is a real pad, so a plain zero-init
     * would skip the skirt forever. */
    uint8_t frozen;
    uint8_t frozen_frames;
#endif

    SystemCoreClockUpdate();

    WS2812_Init();
    Backlight_Init();
    Touch_Input_Init();
    /* Nothing may be resting on a pad while this runs: it is a measurement of
     * the untouched copper, and a finger on it would be baked in as the
     * baseline for the rest of the session. */
    Touch_Input_Calibrate();

    touch_selftest_polarity_test();

#ifndef TOUCH_SELFTEST_PER_PAD
    held = 0U;
    age = TOUCH_SELFTEST_PEAK_HOLD_FRAMES;
#endif
    sweep = TOUCH_SELFTEST_BASELINE_SWEEP_FRAMES;
#ifdef TOUCH_SELFTEST_PER_PAD
    pad_frame = 0U;
    for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
    {
        held_pad[i] = 0U;
        age_pad[i] = TOUCH_SELFTEST_PEAK_HOLD_FRAMES;
    }
#endif
#ifdef TOUCH_SELFTEST_FROZEN_BASELINE
    frozen = TOUCH_PAD_COUNT;
    frozen_frames = 0U;
#endif

    for (;;)
    {
        /* Sample first, then draw, so a frame never shows a number from
         * before the reading that justifies it. */
        Touch_Input_Poll();

        if (sweep > 0U)
        {
            /* The startup sweep: one second per pad, in pad order, in a hue
             * that belongs to no pad. All three baselines in three seconds,
             * then it gets out of the way for good.
             *
             * Which pad is on screen is a countdown, not a division of the
             * remaining frames: sweep is stepped down one frame at a time
             * below, so the pad index has to be recovered from how much of the
             * sweep is left. Integer division here would truncate unevenly and
             * skip or double a pad. */
            remaining = sweep - 1U;
            pad = (uint8_t)((TOUCH_SELFTEST_BASELINE_SWEEP_FRAMES - 1U -
                             remaining) /
                            TOUCH_SELFTEST_SWEEP_FRAMES_PER_PAD);
            if (pad >= TOUCH_PAD_COUNT)
            {
                pad = TOUCH_PAD_COUNT - 1U;
            }
            touch_selftest_show(Touch_Input_Baseline(pad),
                                TOUCH_SELFTEST_BASELINE_HUE);
            sweep = remaining;
#ifdef TOUCH_SELFTEST_FROZEN_BASELINE
            if (sweep == 0U)
            {
                /* Hand over to the frozen mode as the sweep ends, so the two
                 * modes never both draw a bar in the same frame. */
                frozen = 0U;
                frozen_frames = TOUCH_SELFTEST_FROZEN_FRAMES;
            }
#endif
        }
#ifdef TOUCH_SELFTEST_FROZEN_BASELINE
        else if (frozen < TOUCH_PAD_COUNT)
        {
            /* -DTOUCH_SELFTEST_FROZEN_BASELINE: the same sweep, held forever,
             * five seconds per pad. For reading a baseline off the board with
             * a camera or a notebook, where three seconds of a repeating sweep
             * is not long enough to catch a particular pad. */
            touch_selftest_show(Touch_Input_Baseline(frozen),
                                TOUCH_SELFTEST_BASELINE_HUE);
            --frozen_frames;
            if (frozen_frames == 0U)
            {
                frozen = (uint8_t)((frozen + 1U) % TOUCH_PAD_COUNT);
                frozen_frames = TOUCH_SELFTEST_FROZEN_FRAMES;
            }
        }
#endif
#ifdef TOUCH_SELFTEST_PER_PAD
        else
        {
            /* One pad at a time, fixed cycle. Every pad keeps its own gauge, so
             * a peak raised while its slot was off screen is still there when
             * the slot comes round again. */
            for (i = 0U; i < TOUCH_PAD_COUNT; ++i)
            {
                touch_selftest_gauge(touch_selftest_magnitude(i), &held_pad[i],
                                     &age_pad[i]);
            }
            pad = (uint8_t)((pad_frame / TOUCH_SELFTEST_PER_PAD_FRAMES) %
                            TOUCH_PAD_COUNT);
            ++pad_frame;

            if (touch_selftest_is_railed(Touch_Input_Raw(pad)) != 0U)
            {
                touch_selftest_show_railed(touch_selftest_hue_of(pad));
                Delay_Us(TOUCH_SELFTEST_FRAME_US);
                continue;
            }

            shown = (held_pad[pad] > TOUCH_SELFTEST_DELTA_FULL_SCALE)
                        ? 4095U
                        : (uint16_t)(((uint32_t)held_pad[pad] * 4095U) /
                                     TOUCH_SELFTEST_DELTA_FULL_SCALE);
            touch_selftest_show(shown, touch_selftest_hue_of(pad));
        }
#else
        else
        {
            /* Live view: the largest delta across the three pads wins, and the
             * bar shows that pad's peak.
             *
             * Largest, not "the pad that is above the current threshold": the
             * threshold is the thing being calibrated, so letting it decide
             * what to display would make a wrong threshold hide its own
             * evidence. A bare-metal scan with no threshold involved is the
             * only honest way to see what the pads actually do.
             *
             * Ties go to the lowest index, so the hue does not flicker between
             * two equal pads -- the comparison is strict, not >=.
             */
            pad = TOUCH_PAD_SKIRT;
            for (frame = 1U; frame < TOUCH_PAD_COUNT; ++frame)
            {
                if (touch_selftest_magnitude(frame) > touch_selftest_magnitude(pad))
                {
                    pad = frame;
                }
            }

            /* Rail check before anything else. A railed channel has a delta
             * of zero, so it would otherwise be indistinguishable from a pad
             * that simply is not being touched -- and "never responds" is the
             * exact symptom the person flashing this is trying to explain. */
            if (touch_selftest_is_railed(Touch_Input_Raw(pad)) != 0U)
            {
                touch_selftest_show_railed(touch_selftest_hue_of(pad));
                Delay_Us(TOUCH_SELFTEST_FRAME_US);
                continue;
            }

            touch_selftest_gauge(touch_selftest_magnitude(pad), &held, &age);

            /* Scale to full scale, so the bar is a fraction of the ADC range
             * rather than of an arbitrary constant. Saturating means the pad
             * moved further than the display can show, which says the threshold
             * is set too low rather than that a pad is unusually sensitive.
             *
             * The gauge floors at zero because a delta can legitimately be
             * negative -- charge sharing on a noisy pad drifts either way --
             * and a negative delta is not something to encode: it just means
             * this pad is quieter than it was at power-up. The display
             * saturates it to "no bar", which is the same thing as it
             * meaning. */
            if (held > TOUCH_SELFTEST_DELTA_FULL_SCALE)
            {
                shown = 4095U;
            }
            else
            {
                shown = (uint16_t)(((uint32_t)held * 4095U) /
                                   TOUCH_SELFTEST_DELTA_FULL_SCALE);
            }
            touch_selftest_show(shown, touch_selftest_hue_of(pad));
        }
#endif

        Delay_Us(TOUCH_SELFTEST_FRAME_US);
    }
}
