#!/usr/bin/env python3
"""Host assertions for smooth LED transitions and 100 Hz activity presentation.

The LED layer used to have three visible discontinuities reported on the bench:

  * entering the cooperative charge effect replaced the selected pattern in one
    frame (no transition);
  * masterspark_charge re-rolled a random hue on every LED every frame and
    stepped brightness by 4 levels per frame from 100 ms quantized touch levels,
    so the charge looked flickery / low-frame-rate;
  * brightness changes snapped the actual layer (`snap_pending` on every LED),
    so cycling brightness was a hard cut.

The tests below compile the real led_animation.c and sample the pixels it
actually writes, every 10 ms frame. They pin the user-visible properties rather
than the exact constants:

  - entering and leaving the activity overlay crossfades over multiple frames;
  - the charge ramp advances continuously between the 100 ms touch levels and
    holds a steady, non-flickering warm colour (small per-frame RGB deltas);
  - the release burst still reaches bright values but no longer jumps between
    off and full in one frame;
  - brightness changes fade over multiple 100 Hz frames, including the 50 Hz
    gated icy style, instead of snapping.
"""

import os
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP_DIR = os.path.join(HERE, "..", "dap")

STUB_CH32V20X = """
#ifndef STUB_CH32V20X_H
#define STUB_CH32V20X_H
#include <stdint.h>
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
#include "ws2812.h"
#include "backlight.h"

uint32_t SystemCoreClock = 96000000U;
static SysTick_Type systick;
SysTick_Type *SysTick = &systick;

/* Include the module under test so its private timing constants stay the
 * source of truth, while assertions still read the drawn pixels. */
#include "led_animation.c"

static uint8_t px[8][3];

void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{
    if (i < 8U) { px[i][0] = r; px[i][1] = g; px[i][2] = b; }
}
void WS2812_SetPhysicalPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{
    (void)i; (void)r; (void)g; (void)b;
}
void WS2812_Clear(void) { }
void WS2812_Show(void) { }
void Backlight_Init(void) { }
void Backlight_Set(uint8_t on) { (void)on; }

static void step_ms(int ms)
{
    int i;
    for (i = 0; i < ms; ++i) {
        systick.SR |= 1U;
        LED_Animation_Service();
    }
}

static void emit(const char *tag, int frame)
{
    int i;
    printf("%s %d", tag, frame);
    for (i = 0; i < 6; ++i) {
        printf(" %u,%u,%u", px[i][0], px[i][1], px[i][2]);
    }
    printf("\n");
}

static void run_tag(const char *tag, int frames)
{
    int f;
    for (f = 0; f < frames; ++f) {
        emit(tag, f);
        step_ms(10);
    }
}

int main(void)
{
    int f;

    LED_Animation_Init();
    LED_Animation_SetPattern(LED_PATTERNICY);
    LED_Animation_SetQuiet(1U);
    LED_Animation_SetBrightness(1U);
    step_ms(1500);

    /* Cooperative charge in the same stepped cadence as Touch_Input_Service:
     * ten levels spread over 1 s, sampled here every 100 ms. */
    for (f = 0; f < 200; ++f) {
        if ((f >= 10) && (f <= 100) && ((f - 10) % 10 == 0)) {
            int level = ((f - 10) / 10) + 1; /* 1..10 */
            if (level > 10) level = 10;
            LED_Animation_SetLocalCharge((uint8_t)((level * 39) / 10));
        }
        emit("ramp", f);
        step_ms(10);
    }

    /* Hold at full gauge: the charge must keep moving smoothly without flicker. */
    run_tag("hold", 80);

    /* Normal release path used by the cooperative gesture: clear local charge
     * and raise the release event (the firmware does both together). */
    LED_Animation_SetLocalCharge(0U);
    LED_Activity_Event();
    run_tag("release", 180);
    step_ms(500);

    /* A remote hold that simply disappears (no release event): gauge decays,
     * then the overlay fades back to the selected pattern. */
    LED_Animation_SetRemoteCharge(39U);
    step_ms(800);
    LED_Animation_SetRemoteCharge(0U);
    run_tag("drop", 180);
    step_ms(500);

    /* Brightness change on the slow flow pattern: max channel moves smoothly
     * and monotonically over many 10 ms frames, both directions. */
    LED_Animation_SetPattern(LED_PATTERN_GAMING);
    LED_Animation_SetQuiet(0U);
    LED_Animation_SetBrightness(1U);
    step_ms(800);
    LED_Animation_SetBrightness(3U);
    run_tag("bup", 80);
    LED_Animation_SetBrightness(0U);
    run_tag("bdn", 80);

    /* Brightness on the 50 Hz-gated icy style: must still ease every frame
     * instead of snapping or waiting for the reference-chase hold beat. */
    LED_Animation_SetPattern(LED_PATTERNICY);
    LED_Animation_SetQuiet(1U);
    LED_Animation_SetBrightness(1U);
    step_ms(1500);
    LED_Animation_SetBrightness(3U);
    run_tag("biup", 80);
    LED_Animation_SetBrightness(0U);
    run_tag("bidn", 80);

    return 0;
}
"""


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        found = shutil.which(candidate)
        if found:
            return found
    return None


class LedTransitionsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = _cc()
        if cc is None:
            raise unittest.SkipTest("no host C compiler on PATH")
        cls.tmp = tempfile.mkdtemp(prefix="led_transitions_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)
        for name, body in (
            ("ch32v20x.h", STUB_CH32V20X),
            ("ws2812.h", STUB_WS2812),
            ("backlight.h", STUB_BACKLIGHT),
        ):
            with open(os.path.join(stub_dir, name), "w", encoding="utf-8") as h:
                h.write(body)
        src = os.path.join(cls.tmp, "h.c")
        with open(src, "w", encoding="utf-8") as h:
            h.write(HARNESS)
        exe = os.path.join(cls.tmp, "h")
        build = subprocess.run(
            [cc, "-O0", "-g", "-I", stub_dir, "-I", DAP_DIR, "-o", exe, src],
            capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError("failed to build LED transition harness:\n%s"
                                 % build.stderr[-4000:])
        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError("LED transition harness failed:\n%s" % run.stderr)
        cls.rows = {}
        for line in run.stdout.splitlines():
            parts = line.split()
            if len(parts) != 8:
                continue
            tag = parts[0]
            frame = int(parts[1])
            pixels = [tuple(int(x) for x in p.split(",")) for p in parts[2:]]
            cls.rows.setdefault(tag, []).append((frame, pixels))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp", ""), ignore_errors=True)

    def series(self, tag):
        self.assertIn(tag, self.rows, "harness emitted no %r rows" % tag)
        return self.rows[tag]

    @staticmethod
    def frame_delta(a, b):
        return max(abs(x - y) for pa, pb in zip(a, b) for x, y in zip(pa, pb))

    @staticmethod
    def max_channel(pixels):
        return max(max(p) for p in pixels)

    def test_charge_ramp_is_continuous_and_not_snapped(self):
        rows = self.series("ramp")
        vals = [self.max_channel(p) for _, p in rows]
        deltas = [self.frame_delta(a, b)
                  for (_, a), (_, b) in zip(rows, rows[1:])]
        base = vals[0]
        peak = max(vals)
        self.assertGreater(peak - base, 40,
                           "charge never became visibly brighter (%d -> %d)"
                           % (base, peak))
        # The old code stepped 4 V levels per frame and held between 100 ms
        # touch samples; the smoothed version must advance between them.
        rise = [i for i, v in enumerate(vals) if v > base]
        self.assertGreater(len(rise), 20,
                           "charge should rise over many frames, not jump")
        self.assertLessEqual(max(deltas), 12,
                             "charge jumped %d RGB levels in one frame"
                             % max(deltas))
        # Measure stalls only once the ramp is actually under way: the frames
        # before the first touch level and after the plateau are legitimately
        # static brightness (the hue wave still moves RGB by 1 level).
        start = rise[0]
        end = max(i for i, v in enumerate(vals) if v < peak)
        longest_flat = 0
        current = 0
        for d in deltas[start:end]:
            if d == 0:
                current += 1
                longest_flat = max(longest_flat, current)
            else:
                current = 0
        self.assertLessEqual(longest_flat, 4,
                             "charge stood still for %d consecutive frames"
                             % longest_flat)
        # The very first frame of the charge must not already be the final look.
        self.assertLess(vals[0], peak - 20,
                        "charge arrived in the first frame instead of fading in")

    def test_charge_fades_in_from_the_pattern(self):
        rows = self.series("ramp")
        vals = [self.max_channel(p) for _, p in rows]
        # Before the first touch level the strip is the resting icy level (V3).
        self.assertLessEqual(max(vals[:8]), 4)
        # There must be a run of intermediate frames between rest and charge.
        intermediate = [v for v in vals if 4 < v < 70]
        self.assertGreater(len(intermediate), 15,
                           "charge has no visible fade-in window (only %d "
                           "intermediate frames)" % len(intermediate))

    def test_charge_hold_is_smooth_and_does_not_flicker(self):
        rows = self.series("hold")
        deltas = [self.frame_delta(a, b)
                  for (_, a), (_, b) in zip(rows, rows[1:])]
        self.assertLessEqual(max(deltas), 3,
                             "held charge flickered by %d RGB levels in one "
                             "frame" % max(deltas))
        # It must still be alive (the slow warm hue wave), not a frozen frame.
        self.assertGreater(sum(1 for d in deltas if d > 0), 40,
                           "held charge stopped moving; expected a slow wave")

    def test_release_burst_is_smooth_and_still_bright(self):
        rows = self.series("release")
        vals = [self.max_channel(p) for _, p in rows]
        deltas = [self.frame_delta(a, b)
                  for (_, a), (_, b) in zip(rows, rows[1:])]
        self.assertGreater(max(vals), 150,
                           "release burst lost its brightness (peak %d)"
                           % max(vals))
        self.assertLessEqual(max(deltas), 20,
                             "release jumped %d RGB levels in one frame"
                             % max(deltas))
        # It must return to the resting icy level eventually.
        self.assertLessEqual(vals[-1], 4,
                             "release never returned to the base pattern (%d)"
                             % vals[-1])

    def test_remote_charge_drop_fades_back(self):
        rows = self.series("drop")
        vals = [self.max_channel(p) for _, p in rows]
        deltas = [self.frame_delta(a, b)
                  for (_, a), (_, b) in zip(rows, rows[1:])]
        self.assertGreater(vals[0], 50,
                           "remote charge hold did not show before dropping")
        self.assertLessEqual(max(deltas), 12,
                             "fade back to pattern jumped %d levels"
                             % max(deltas))
        self.assertLessEqual(vals[-1], 4,
                             "drop never returned to base (%d)" % vals[-1])
        # Gauge decay + fade-out must span many frames, not one cut.
        changed = sum(1 for a, b in zip(vals, vals[1:]) if a != b)
        self.assertGreater(changed, 15,
                           "fade-out changed only %d frames" % changed)

    def test_brightness_changes_ease_monotonically_on_gaming(self):
        for tag, expected_hi in (("bup", 3), ("bdn", 0)):
            rows = self.series(tag)
            vals = [self.max_channel(p) for _, p in rows]
            start, end = vals[0], vals[-1]
            self.assertNotEqual(start, end,
                                "%s did not change brightness" % tag)
            if tag == "bup":
                self.assertTrue(end > start, "%s did not brighten" % tag)
            else:
                self.assertTrue(end < start, "%s did not dim" % tag)
            # Monotonic within a couple of jitter levels (none expected on
            # gaming's saturated flow, but keep tolerance for rounding).
            for a, b in zip(vals, vals[1:]):
                if tag == "bup":
                    self.assertGreaterEqual(b, a - 1)
                else:
                    self.assertLessEqual(b, a + 1)
            # It must take multiple frames, and finish in the intended window.
            changed = [i for i in range(1, len(vals)) if vals[i] != vals[i - 1]]
            self.assertGreaterEqual(len(changed), 8,
                                    "%s snapped (%d changing frames)"
                                    % (tag, len(changed)))
            first_move = changed[0]
            self.assertGreater(first_move, 0, "%s moved on frame 0" % tag)
            self.assertLessEqual(changed[-1], 35,
                                 "%s took %d frames to settle"
                                 % (tag, changed[-1]))
            self.assertLessEqual(
                max(abs(vals[i] - vals[i - 1]) for i in range(1, len(vals))),
                10, "%s stepped more than 10 V levels in one frame" % tag)

    def test_brightness_change_eases_on_icy_despite_50hz_gate(self):
        for tag in ("biup", "bidn"):
            rows = self.series(tag)
            vals = [self.max_channel(p) for _, p in rows]
            self.assertNotEqual(vals[0], vals[-1], "%s did not move" % tag)
            changed = [i for i in range(1, len(vals)) if vals[i] != vals[i - 1]]
            self.assertGreaterEqual(len(changed), 5,
                                    "%s did not ease on icy (%d changes)"
                                    % (tag, len(changed)))
            self.assertLessEqual(changed[-1], 20,
                                 "%s took %d frames on icy"
                                 % (tag, changed[-1]))
            self.assertLessEqual(
                max(abs(vals[i] - vals[i - 1]) for i in range(1, len(vals))),
                3, "%s jumped on icy" % tag)


if __name__ == "__main__":
    unittest.main()
