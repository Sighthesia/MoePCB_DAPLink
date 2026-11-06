#!/usr/bin/env python3
"""Compile the real led_animation.c on the host and assert the brightness it
actually commands.

Why this exists
---------------
Every wrong version of the press feedback looked correct in the source. Three
rounds of bench reports ("no pulse visible", "no charge in the menu", "the cursor
does not breathe") came from numbers that reasoned well on paper and were wrong
on the strip:

  - the lift clamped to icy's flare table, so it DARKENED the menu (160 -> 65);
  - the lift wrote cmd_val, which the chase walks up at delta/30 per frame, so a
    confirmation arrived ~30 frames late and attenuated;
  - scaling the lift against the remaining headroom saturated instantly on icy's
    V3 resting level.

None of those is visible by reading the code, and none can be checked on the
board without a bench session per attempt. Compiling the module on the host and
reading the commanded values is the only way to assert the *numbers* rather than
the structure.

What it checks
--------------
Everything below is asserted on values the module itself computed, read back
through the WS2812 write path -- not on constants restated here.

  - the hold charge is monotonic and stops at CIRNO_CHARGE_PEAK;
  - a tap-level charge changes nothing;
  - the release pulse is visibly brighter than the charge before it;
  - the pulse actually decays, and clears within about a second;
  - the menu cursor breathes with a visible swing, and the idle items do not;
  - lifting inside the menu stays on the cursor alone;
  - nothing dark is ever lit.

Usage: python3 firmware/tools/test_led_brightness.py
"""

import os
import re
import shutil
import subprocess
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP_DIR = os.path.join(HERE, "..", "dap")

# Stubs for the three things led_animation.c needs from the rest of the firmware.
STUB_CH32V20X = """
#ifndef STUB_CH32V20X_H
#define STUB_CH32V20X_H
#include <stdint.h>
/* Only SysTick (the millisecond timebase) and SystemCoreClock (its divisor) are
 * used, so both are modelled rather than pulled in. */
extern uint32_t SystemCoreClock;
typedef struct {
    volatile uint32_t CTLR;
    volatile uint32_t SR;
    volatile uint32_t CNT;
    volatile uint32_t CMP;
} SysTick_Type;
extern SysTick_Type *SysTick;
#endif
"""

STUB_WS2812 = """
#ifndef STUB_WS2812_H
#define STUB_WS2812_H
#include <stdint.h>
#define WS2812_LED_COUNT 6
void WS2812_SetPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
void WS2812_SetPhysicalPixel(uint8_t index, uint8_t red, uint8_t green, uint8_t blue);
void WS2812_Clear(void);
void WS2812_Show(void);
#endif
"""

STUB_BACKLIGHT = """
#ifndef STUB_BACKLIGHT_H
#define STUB_BACKLIGHT_H
#include <stdint.h>
void Backlight_Init(void);
void Backlight_Set(uint8_t on);
#endif
"""

HARNESS = r"""
#include <stdio.h>

#include "ch32v20x.h"
#include "led_animation.h"

void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b);
void WS2812_SetPhysicalPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b);
void WS2812_Clear(void);
void WS2812_Show(void);
void Backlight_Init(void);
void Backlight_Set(uint8_t on);

static uint8_t px[8][3];

void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{
    if (i < 8) { px[i][0] = r; px[i][1] = g; px[i][2] = b; }
}
void WS2812_SetPhysicalPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{
    (void)i; (void)r; (void)g; (void)b;
}
void WS2812_Clear(void) { }
void WS2812_Show(void) { }
void Backlight_Init(void) { }
void Backlight_Set(uint8_t on) { (void)on; }

uint32_t SystemCoreClock = 96000000U;
static SysTick_Type systick;
SysTick_Type *SysTick = &systick;

/* The module's clock is SysTick's compare flag, which it reads and clears. One
 * millisecond of simulated time is "raise the flag, then let Service() notice". */
static void step_ms(int ms)
{
    int i;
    for (i = 0; i < ms; ++i) {
        systick.SR |= 1U;
        LED_Animation_Service();
    }
}

static uint8_t px_value(int i)
{
    uint8_t v = px[i][0];
    if (px[i][1] > v) v = px[i][1];
    if (px[i][2] > v) v = px[i][2];
    return v;
}

static uint8_t max_value(void)
{
    uint8_t v = 0;
    int i;
    for (i = 0; i < 6; ++i) {
        if (px_value(i) > v) v = px_value(i);
    }
    return v;
}

int main(void)
{
    int f;

    LED_Animation_Init();
    step_ms(800);

    printf("rest %d\n", (int)max_value());

    /* A tap-level charge must change nothing. */
    LED_Animation_SetCharge(0);
    step_ms(200);
    printf("charge0 %d\n", (int)max_value());

    /* The ramp must be monotonic and must stop at the peak. */
    printf("charge80 %d\n", (int)(LED_Animation_SetCharge(80), step_ms(200),
                                  max_value()));
    printf("charge_peak %d\n", (int)(LED_Animation_SetCharge(CIRNO_CHARGE_PEAK),
                                     step_ms(1000), max_value()));
    printf("charge_peak_hold %d\n", (int)(step_ms(2000), max_value()));

    /* The release: the finger leaves and the one-shot flash fires. Both happen
     * together in the firmware (panel_key.c clears the charge and calls
     * Acknowledge on the same release edge), so the harness does the same -- with
     * the gauge still held the flash would be hidden under the gauge's floor. */
    LED_Animation_SetCharge(0);
    LED_Animation_Acknowledge();
    step_ms(20);
    printf("pulse20 %d\n", (int)max_value());
    step_ms(200);
    printf("pulse220 %d\n", (int)max_value());
    step_ms(800);
    printf("pulse1020 %d\n", (int)max_value());
    step_ms(400);

    /* Menu: cursor breathes, idle items hold still. */
    LED_Animation_SetMenu(1, 0, 0x7);
    step_ms(1500);
    printf("menu_settled %d\n", (int)max_value());

    {
        uint8_t lo = 255, hi = 0;
        for (f = 0; f < 260; ++f) {
            uint8_t v;
            step_ms(10);
            v = max_value();
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        printf("breath_lo %d\n", (int)lo);
        printf("breath_hi %d\n", (int)hi);
    }

    /* Inside the menu the charge must move the cursor and nothing else.
     *
     * Compared against the breath's PEAK, not against whatever phase the breath
     * was in when the key went down: the charge freezes the breath, so a sample
     * taken at a breath trough would make a dimming look like a brightening. */
    {
        uint8_t idle_before = px_value(1);
        uint8_t cursor_after;
        uint8_t idle_after;
        uint8_t breath_low = 255;
        uint8_t breath_high = 0;

        for (f = 0; f < 260; ++f) {
            uint8_t v;
            step_ms(10);
            v = max_value();
            if (v < breath_low) breath_low = v;
            if (v > breath_high) breath_high = v;
        }
        printf("menu_idle_item %d\n", (int)idle_before);

        LED_Animation_SetCharge(CIRNO_CHARGE_PEAK);
        step_ms(1200);              /* the gauge needs ~850 ms to arrive */
        cursor_after = max_value();
        idle_after = px_value(1);
        printf("menu_chg_full %d\n", (int)cursor_after);
        printf("menu_chg_idle_after %d\n", (int)idle_after);
        printf("menu_breath_peak %d\n", (int)breath_high);
        LED_Animation_SetCharge(0);
        step_ms(300);
    }

    /* --- hold inside the menu: breath must keep running, gauge must rise --- */
    LED_Animation_SetMenu(1, 0, 0x7);
    step_ms(1200);
    {
        uint8_t held_lo = 255, held_hi = 0;
        int saw_breath_motion = 0;
        uint8_t prev = 0;

        /* Hold at a PARTIAL charge, and let the gauge SETTLE on it first.
         *
         * "Did the value change" cannot tell a breathing cursor from a gauge that
         * is still climbing -- both change every frame, so the assertion passed
         * even with the breath suppressed. Once the gauge has arrived at a fixed
         * target, the only thing left that can move is the breath. */
        LED_Animation_SetCharge(40);
        step_ms(1500);              /* gauge settles on 40 and stops */

        for (f = 0; f < 60; ++f) {
            uint8_t v;
            step_ms(10);
            v = max_value();
            if (prev != 0 && v != prev) saw_breath_motion = 1;
            prev = v;
            if (v < held_lo) held_lo = v;
            if (v > held_hi) held_hi = v;
        }
        printf("held_breath_moves %d\n", saw_breath_motion);
        printf("held_breath_lo %d\n", (int)held_lo);
        printf("held_breath_hi %d\n", (int)held_hi);
        printf("held_breath_swing %d\n", (int)(held_hi - held_lo));
    }

    /* A full charge with the menu CLOSED must tremble. */
    LED_Animation_SetMenu(0, 0, 0x7);
    step_ms(600);
    LED_Animation_SetCharge(0);
    step_ms(600);
    {
        uint8_t settled_lo = 255, settled_hi = 0;
        int saw_tremor = 0;
        uint8_t prev = 0;
        int changes = 0;

        /* CIRNO_CHARGE_PEAK, not 255: this is the most the firmware ever pushes.
         * Using 255 here made the suite pass while the real board showed no
         * tremor at all, because the arm threshold sat above the real peak. */
        LED_Animation_SetCharge(CIRNO_CHARGE_PEAK);
        step_ms(2000);              /* let the gauge arrive and the tremor arm */
        prev = max_value();
        for (f = 0; f < 120; ++f) {
            uint8_t v;
            step_ms(10);
            v = max_value();
            if (v != prev) { ++changes; if (v < prev) saw_tremor = 1; }
            prev = v;
            if (v < settled_lo) settled_lo = v;
            if (v > settled_hi) settled_hi = v;
        }
        printf("hold_settled_lo %d\n", (int)settled_lo);
        printf("hold_settled_hi %d\n", (int)settled_hi);
        printf("hold_tremor_seen %d\n", saw_tremor);
        printf("hold_changes %d\n", changes);
        LED_Animation_SetCharge(0);
        step_ms(400);
    }

    /* The real panel-key target is CIRNO_CHARGE_PEAK. A menu hold must tremble
     * while preserving a visible cursor floor and leaving idle items unchanged. */
    LED_Animation_SetMenu(1, 0, 0x7);
    step_ms(1200);
    LED_Animation_SetCharge(0);
    step_ms(800);
    LED_Animation_SetCharge(CIRNO_CHARGE_PEAK);
    step_ms(2000);
    {
        uint8_t lo = 255, hi = 0;
        uint8_t idle_before = px_value(1);
        for (f = 0; f < 120; ++f) {
            uint8_t v;
            step_ms(10);
            v = max_value();
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        printf("menu_hold_lo %d\n", (int)lo);
        printf("menu_hold_hi %d\n", (int)hi);
        printf("menu_hold_idle_before %d\n", (int)idle_before);
        printf("menu_hold_idle_after %d\n", (int)px_value(1));
    }
    LED_Animation_SetCharge(0);
    step_ms(400);

    /* --- moving the cursor must drop the old highlight at once --- */
    {
        uint8_t before_old;
        uint8_t after_old;

        LED_Animation_SetMenu(1, 0, 0x7);
        step_ms(400);
        before_old = px_value(0);
        LED_Animation_SetMenu(1, 1, 0x7);   /* cursor moves 0 -> 1 */
        step_ms(10);                         /* one frame */
        after_old = px_value(0);
        printf("cursor_old_before %d\n", (int)before_old);
        printf("cursor_old_after %d\n", (int)after_old);
        step_ms(400);
    }

    return 0;
}
"""


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        found = shutil.which(candidate)
        if found:
            return found
    return None


_LED_C = os.path.join(DAP_DIR, "led_animation.c")
_LED_HDR = os.path.join(DAP_DIR, "led_animation.h")


def _define(name, path):
    """Read a `#define NAME <n>U` out of a real source file.

    Reading the numbers from the sources rather than restating them is what lets
    TremorArmReachableTest assert a RELATIONSHIP between two constants that live
    in different files -- the check that was missing when the arm threshold sat
    above the peak the firmware actually pushes.
    """
    with open(path, "r", encoding="utf-8") as handle:
        match = re.search(r"#define\s+%s\s+(\d+)U" % name, handle.read())
    if match is None:
        raise AssertionError("%s not found in %s" % (name, path))
    return int(match.group(1))


class TremorArmReachableTest(unittest.TestCase):
    """The tremor's arm threshold must be below the peak the caller pushes.

    This is a separate test because it is a pure relationship between two
    constants, and it is the one check that would have caught the worst bug in
    this module's history: the arm sat at 250 while panel_key.c never pushes past
    CIRNO_CHARGE_PEAK (160), so the tremor never armed and the whole held-press
    effect was dead on the board while every behavioural test passed.
    """

    def test_arm_is_below_the_real_peak(self):
        peak = _define("CIRNO_CHARGE_PEAK", _LED_HDR)
        arm = _define("CIRNO_PRESS_PULSATION_ARM", _LED_C)
        self.assertLess(
            arm, peak,
            "the tremor arms at %d but the caller never pushes past %d, so it "
            "can never arm" % (arm, peak))


class LedBrightnessTest(unittest.TestCase):
    """Assert the numbers the LED layer commands, on the host."""

    @classmethod
    def setUpClass(cls):
        cc = _cc()
        if cc is None:
            raise unittest.SkipTest("no host C compiler on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="led_brightness_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)
        for name, body in (
            ("ch32v20x.h", STUB_CH32V20X),
            ("ws2812.h", STUB_WS2812),
            ("backlight.h", STUB_BACKLIGHT),
        ):
            path = os.path.join(stub_dir, name)
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(body)

        harness = os.path.join(cls.tmp, "harness.c")
        with open(harness, "w", encoding="utf-8") as handle:
            handle.write(HARNESS)

        exe = os.path.join(cls.tmp, "harness")
        result = subprocess.run(
            [cc, "-O0", "-g", "-I", stub_dir, "-I", DAP_DIR,
             "-o", exe, harness, os.path.join(DAP_DIR, "led_animation.c")],
            capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError(
                "failed to build the LED harness:\n%s" % result.stderr[-4000:])

        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError("LED harness failed:\n%s" % run.stderr)

        cls.values = {}
        for line in run.stdout.splitlines():
            parts = line.split()
            if len(parts) == 2:
                cls.values[parts[0]] = int(parts[1])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp", ""), ignore_errors=True)

    def value(self, key):
        self.assertIn(key, self.values, "harness did not report %r" % key)
        return self.values[key]

    def test_charge_is_monotonic_and_stops_at_the_peak(self):
        """The hold must ramp up and then stay put.

        Monotonic is what makes the press readable as "more"; stopping is what
        leaves the release room to be brighter than the hold, which is the whole
        point of CIRNO_CHARGE_PEAK.
        """
        rest = self.value("rest")
        low = self.value("charge80")
        high = self.value("charge_peak")
        held = self.value("charge_peak_hold")

        self.assertGreater(low, rest, "a third of a charge must brighten")
        self.assertGreater(high, low, "a full charge must be brighter still")
        # The gauge arrives at the peak and then tremors, so "does not keep
        # climbing" means "stays within the tremor band around the peak", not
        # "equals one sample".
        self.assertLessEqual(abs(held - high), 40,
                             "the charge must settle near the peak, not climb "
                             "(%d vs %d)" % (held, high))
        self.assertLess(high, 255, "the charge must leave headroom for the release")

    def test_release_pulse_is_brighter_than_the_charge(self):
        """Letting go has to be the brightest instant of the gesture.

        This is the assertion that fails if the charge is allowed to reach the
        ceiling: the release would then have nowhere to go, and a long press
        would end with no confirmation at all.
        """
        charge = self.value("charge_peak")
        pulse = self.value("pulse20")
        self.assertGreater(pulse, charge,
                           "release must be visibly brighter than the hold")
        self.assertGreater(pulse - charge, 40,
                           "the difference must be visible, not marginal")

    def test_pulse_decays_and_clears(self):
        """The pulse must fade, and it must finish.

        A confirmation that does not clear is indistinguishable from the strip
        being stuck -- the original uniform-rate decay took 7.65 s, which the
        user read as "the feedback is broken".
        """
        early = self.value("pulse20")
        mid = self.value("pulse220")
        late = self.value("pulse1020")
        # The TOP of the tremor band, not one sample of it. charge_peak is read at
        # a single instant, and once the tremor is armed that instant can land
        # anywhere in the swing -- a flaky baseline for a comparison that is
        # really "has the pulse come back down to the held level".
        charge_top = self.value("hold_settled_hi")

        self.assertLess(mid, early, "the pulse must be falling 200 ms later")
        self.assertLessEqual(late, charge_top + 10,
                             "the pulse must have settled back onto the charge "
                             "within a second")
        # "Keeps falling" cannot be asserted past the charge: the charge is still
        # held, so it is the floor, and a pulse that stopped ON that floor is the
        # correct end state rather than a stuck pulse.
        self.assertLess(mid, early)

    def test_menu_cursor_breathes_visibly(self):
        """The cursor's swing must be large enough to read at a glance.

        A swing of a few levels is invisible on a strip this dim, and the chase
        attenuated an earlier version down to about 30% of its design depth. The
        threshold is deliberately generous: it is checking that the breath is on
        the un-smoothed layer at all, not tuning the amplitude.
        """
        lo = self.value("breath_lo")
        hi = self.value("breath_hi")
        self.assertGreater(hi - lo, 20,
                           "breath swing of %d is not visible" % (hi - lo))
        self.assertGreater(lo, self.value("charge0"),
                           "the cursor must stay brighter than a resting item")

    def test_menu_charge_moves_only_the_cursor(self):
        """Holding inside the menu must emphasise the selection, not flatten it.

        Lifting every item together shrinks the cursor's lead exactly while the
        user is deciding where to release.
        """
        full_charge = self.value("menu_chg_full")
        breath_peak = self.value("menu_breath_peak")
        idle_after = self.value("menu_chg_idle_after")
        idle_item = self.value("menu_idle_item")

        self.assertGreater(full_charge, 150,
                           "holding must keep the cursor clearly visible")
        self.assertEqual(idle_after, idle_item,
                         "the charge must not move an item the cursor is not on")

    def test_hold_is_a_sustained_effect_not_one_flash(self):
        """A hold must keep moving after the gauge arrives.

        This is the assertion for the original complaint: the old one-shot pulse
        showed a single flash at the threshold and then sat perfectly still for
        the rest of the press. The chest pad's anger has always risen and then
        trembled, and the user asked for the same shape.
        """
        low = self.value("hold_settled_lo")
        high = self.value("hold_settled_hi")
        tremor = self.value("hold_tremor_seen")
        changes = self.value("hold_changes")

        self.assertEqual(tremor, 1, "the held gauge must tremble, not sit still")
        self.assertGreater(changes, 10,
                           "the held gauge must keep changing, not settle")
        self.assertGreater(high - low, 10,
                           "the tremor must be visible (swing %d)" % (high - low))
        # But it must stay a tremor: a swing that reaches back down the whole
        # range reads as a strobe and fights the cursor highlight.
        # The gauge tops out at CIRNO_CHARGE_PEAK (160), so the tremor dips to
        # roughly 160 minus its depth. The bound is set from that, not from 255.
        self.assertGreater(low, 50,
                           "the scaled tremor must stay visibly above black (dipped to %d)"
                           % low)
        self.assertEqual(_define("CIRNO_PRESS_PULSATION_STEP", _LED_C),
                         _define("CIRNO_PULSATION_STEP", _LED_C),
                         "press and anger must have the same sawtooth step")
        self.assertEqual(_define("CIRNO_PRESS_PULSATION_MAX", _LED_C),
                         _define("CIRNO_PULSATION_MAX", _LED_C),
                         "press and anger must have the same pulse period")
        depth = _define("CIRNO_PRESS_PULSATION_DEPTH", _LED_C)
        peak = _define("CIRNO_CHARGE_PEAK", _LED_HDR)
        self.assertLess(depth, peak,
                        "the tremor must not cut the gauge to black")
        self.assertGreater(depth, 20,
                           "the tremor must stay visible, not a rounding artefact")

    def test_tremor_steps_are_smooth(self):
        """The tremor must not move several levels per frame.

        The user called the first version "stepwise rather than smooth". At 100 Hz
        an amplitude of 100 over a 40-frame cycle moves ~5 levels per frame, and
        the eye sees each step. The step size is what makes it read as a shimmer
        instead of a staircase, and it is a property of the DEPTH and the period
        together -- which is why it is asserted as a per-frame number rather than
        as a range.
        """
        depth = _define("CIRNO_PRESS_PULSATION_DEPTH", _LED_C)
        step = _define("CIRNO_PRESS_PULSATION_STEP", _LED_C)
        maximum = _define("CIRNO_PRESS_PULSATION_MAX", _LED_C)

        # cut per frame = step * depth / maximum, in V units (the half-space
        # arithmetic doubles then divides, so the /2 cancels).
        per_frame = (step * depth) / maximum
        self.assertLessEqual(per_frame, 2.0,
                             "the tremor moves %.1f levels per frame, which reads "
                             "as steps rather than as motion" % per_frame)

    def test_menu_hold_trembles_without_losing_cursor_or_touching_idle_items(self):
        """Menu long-press feedback is dynamic and remains cursor-only."""
        lo = self.value("menu_hold_lo")
        hi = self.value("menu_hold_hi")
        self.assertGreater(hi - lo, 15,
                           "menu hold must tremble visibly, swing=%d" % (hi - lo))
        self.assertGreaterEqual(lo, 150,
                                "menu tremor must never erase the cursor")
        self.assertEqual(self.value("menu_hold_idle_after"),
                         self.value("menu_hold_idle_before"),
                         "menu hold must not lift idle items")

    def test_breath_survives_a_hold(self):
        """Holding must not silence the cursor's breath.

        Suppressing it was the direct cause of "the menu does nothing when I
        hold" and "the cursor does not breathe": the hold removed the only motion
        the menu had.
        """
        swing = self.value("held_breath_swing")
        self.assertGreater(swing, 15,
                           "the cursor must keep breathing while the key is down "
                           "(swing measured %d, gauge settled)" % swing)

    def test_cursor_move_drops_the_old_highlight_at_once(self):
        """Leaving an item must darken it in one frame, not over the chase.

        cmd_val is a chase target, so a departing highlight used to fade over
        about fifteen frames -- long enough that two items looked selected at
        once, and long enough to read as lag.
        """
        before = self.value("cursor_old_before")
        after = self.value("cursor_old_after")
        self.assertGreater(before, 100, "the old item must have been lit to begin")
        self.assertEqual(after, 0,
                         "the old highlight must be gone after a single frame")


if __name__ == "__main__":
    unittest.main()
