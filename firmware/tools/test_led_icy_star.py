"""ICY colour/decay alignment and twinklestar sub-mode B, on the host.

What is being pinned (`.specs/moepcb-icy-star-alignment.md`):

  AC-01  the icy flare's colour is the reference's: mutually exclusive
         blue/yellow branches, hue drawn from a max-EXCLUSIVE range, the blue
         saturation drawn as `random(210,330)` and clamped to 255 (S[] and
         S_raw[] are float in MoePCB.h -- there is no eight-bit wrap), yellow at
         180, and the commanded saturation losing three per reference frame
         while the actual value follows at the shared chase's one tenth.
  AC-02  the flare's brightness is the reference's V_raw: it lands on the hit's
         level and then follows `V_raw += (V - V_raw) / 30` (a fixed half-level
         step below V_raw 16), one step per 50 Hz-equivalent frame, with the
         board's frame in between showing the same value. The global chase every
         other style uses is untouched.
  AC-03  STAR-A still fades; STAR-B is separately selectable, holds each point
         at the level its last hit drew (sampled from base..twinkle with the top
         excluded), and the skirt cycle is still icy A -> icy B -> gaming.

The harness compiles the REAL `led_animation.c` into itself, because half of
these claims are about state that never reaches a pixel (the commanded
saturation during a flare, the half-level value between two output frames).
Assertions still compare against numbers derived from the reference rather than
from the implementation's own constants: the chase curve is re-derived in Python
from the reference formula, and each hit's random draws are replayed from the
generator so the expected saturation, hue and level are computed, not read back.

Randomness is deterministic because the harness seeds the module's generator
before every frame, which is also how it forces a specific LED onto a specific
branch instead of waiting for a 1-in-200 roll.
"""

import os
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP_DIR = os.path.join(HERE, "..", "dap")
LED_C = os.path.join(DAP_DIR, "led_animation.c")
LED_HDR = os.path.join(DAP_DIR, "led_animation.h")

# The reference's brightness level the harness leaves the module on (the
# power-up default), so "level 1" in the prose below is `LEVEL`.
LEVEL = 1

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

HARNESS = r"""
#include <stdio.h>

#include "ch32v20x.h"
#include "ws2812.h"
#include "backlight.h"

uint32_t SystemCoreClock = 96000000U;
static SysTick_Type systick;
SysTick_Type *SysTick = &systick;

/* The module under test, compiled in: its per-LED state (flash_sat[],
 * raw_val_half[], raw_sat[], star_hold_value[], flare_phase, random_state) is
 * what several of the claims are about, and none of it is reachable through the
 * public API. */
#include "led_animation.c"

/* The brightness level the module powers up on; the harness never changes it. */
#define LEVEL 1U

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

/* One frame is CIRNO_FRAME_MS milliseconds of the SysTick the module polls. */
static void step_frames(unsigned count)
{
    unsigned f;
    unsigned i;

    for (f = 0U; f < count; ++f) {
        for (i = 0U; i < CIRNO_FRAME_MS; ++i) {
            systick.SR |= 1U;
            LED_Animation_Service();
        }
    }
}

/* One frame whose randomness starts from `seed`. Re-seeding every frame is what
 * turns "strike LED 0 on the blue branch" into a deterministic event. */
static void frame_with_seed(uint16_t seed)
{
    random_state = seed;
    step_frames(1U);
}

/* Run one frame whose random rolls land, i.e. a reference (50 Hz) frame.
 *
 * The styles roll on every other board frame, so a forced hit seeded into the
 * frame between would not roll at all -- and would quietly report the previous
 * hit's state. flare_phase is the module's own record of which kind of frame is
 * next: it is 1 after a reference frame and 0 after the frame between. */
static void hit_frame(uint16_t quiet_seed, uint16_t hit_seed)
{
    if (flare_phase != 0U) {
        frame_with_seed(quiet_seed);
    }
    frame_with_seed(hit_seed);
}

/* The `index`th draw the generator makes from `seed`. */
static uint16_t draw_at(uint16_t seed, unsigned index)
{
    uint16_t saved = random_state;
    uint16_t value = 0U;
    unsigned k;

    random_state = seed;
    for (k = 0U; k <= index; ++k) {
        value = NextRandom();
    }
    random_state = saved;
    return value;
}

/* The first seed whose icy frame strikes LED 0. `accent` selects the branch:
 * 0 blue, 1 the 5% yellow accent, -1 either. */
static uint16_t icy_hit_seed(int accent, unsigned skip)
{
    uint32_t s;

    for (s = 1U; s < 65536U; ++s) {
        uint16_t d0 = draw_at((uint16_t)s, 0U);
        uint16_t d1;

        if ((d0 % CIRNO_ICY_FLARE_ODDS) != 0U) { continue; }
        if (accent < 0) {
            if (skip == 0U) { return (uint16_t)s; }
            --skip;
            continue;
        }
        d1 = draw_at((uint16_t)s, 2U);
        if (accent == 1) {
            if ((d1 % 100U) >= 100U - CIRNO_ICY_ACCENT_ODDS) {
                if (skip == 0U) { return (uint16_t)s; }
                --skip;
            }
        } else if ((d1 % 100U) < 100U - CIRNO_ICY_ACCENT_ODDS) {
            if (skip == 0U) { return (uint16_t)s; }
            --skip;
        }
    }
    return 0U;
}

/* A seed under which no LED of one icy frame rolls a hit. */
static uint16_t icy_quiet_seed(void)
{
    uint32_t s;

    for (s = 1U; s < 65536U; ++s) {
        unsigned i;
        int hit = 0;

        for (i = 0U; i < WS2812_LED_COUNT; ++i) {
            if ((draw_at((uint16_t)s, i) % CIRNO_ICY_FLARE_ODDS) == 0U) {
                hit = 1;
                break;
            }
        }
        if (!hit) { return (uint16_t)s; }
    }
    return 0U;
}

/* A seed under which one frame strikes LED 0 and draws exactly `remainder` from
 * a level range of `width`. The roll odds and the width are passed in, so the
 * same search serves both icy and twinklestar sub-mode B. */
static uint16_t level_hit_seed(uint16_t odds, uint16_t width, unsigned remainder)
{
    uint32_t s;

    for (s = 1U; s < 65536U; ++s) {
        uint16_t d0 = draw_at((uint16_t)s, 0U);
        uint16_t d1;

        if ((d0 % odds) != 0U) { continue; }
        d1 = draw_at((uint16_t)s, 1U);
        if ((unsigned)(d1 % width) == remainder) { return (uint16_t)s; }
    }
    return 0U;
}

static uint16_t star_hit_seed(uint16_t odds, unsigned remainder)
{
    return level_hit_seed(odds,
                          (uint16_t)(star_twinkle_table[LEVEL] -
                                     star_base_table[LEVEL]),
                          remainder);
}

/* A seed under which no LED of one twinklestar frame is struck. */
static uint16_t star_quiet_seed(uint16_t odds)
{
    uint32_t s;

    for (s = 1U; s < 65536U; ++s) {
        unsigned i;
        int hit = 0;

        for (i = 0U; i < WS2812_LED_COUNT; ++i) {
            if ((draw_at((uint16_t)s, i) % odds) == 0U) {
                hit = 1;
                break;
            }
        }
        if (!hit) { return (uint16_t)s; }
    }
    return 0U;
}

static unsigned pixel_value(unsigned index)
{
    unsigned v = px[index][0];

    if (px[index][1] > v) { v = px[index][1]; }
    if (px[index][2] > v) { v = px[index][2]; }
    return v;
}

int main(void)
{
    const uint16_t icy_quiet = icy_quiet_seed();
    unsigned index;

    printf("base_level %u\n", (unsigned)icy_base_table[LEVEL]);
    printf("flare_level %u\n", (unsigned)icy_flare_table[LEVEL]);
    printf("star_twinkle %u\n", (unsigned)star_twinkle_table[LEVEL]);
    printf("star_base %u\n", (unsigned)star_base_table[LEVEL]);
    printf("star_hold_odds %u\n", (unsigned)CIRNO_STAR_HOLD_ODDS);
    printf("icy_odds %u\n", (unsigned)CIRNO_ICY_FLARE_ODDS);
    printf("icy_b_odds %u\n", (unsigned)CIRNO_ICY_B_FLARE_ODDS);
    printf("base_saturation %u\n", (unsigned)CIRNO_BASE_SATURATION);
    printf("accent_sat %u\n", (unsigned)CIRNO_ICY_ACCENT_SAT);
    printf("accent_deg %u\n", (unsigned)CIRNO_ICY_ACCENT_HUE_DEG);

    LED_Animation_Init();
    step_frames(60U);           /* past the 48-frame boot ramp */

    printf("rest_raw %u\n", (unsigned)raw_val_half[0]);
    printf("rest_pixel %u\n", pixel_value(0U));
    printf("rest_cmd_sat %u\n", (unsigned)cmd_sat[0]);

    /* ---- AC-01: a forced blue hit ---------------------------------------- */
    {
        uint16_t seed = icy_hit_seed(0, 0U);
        uint16_t sat_draw = (uint16_t)(CIRNO_ICY_SAT_MIN +
                                       (draw_at(seed, 1U) % CIRNO_ICY_SAT_WIDTH));
        uint16_t hue_draw = (uint16_t)(CIRNO_ICY_HUE_MIN_DEG +
                                       (draw_at(seed, 3U) % CIRNO_ICY_HUE_SPAN_DEG));
        uint16_t expected_sat = (sat_draw > 255U) ? 255U : sat_draw;

        icy_last_led = WS2812_LED_COUNT;   /* no LED is "the previous one" */
        hit_frame(icy_quiet, seed);
        printf("blue_sat %u\n", (unsigned)flash_sat[0]);
        printf("blue_sat_draw %u\n", (unsigned)sat_draw);
        printf("blue_sat_expected %u\n", (unsigned)expected_sat);
        printf("blue_rsat %u\n", (unsigned)raw_sat[0]);
        printf("blue_cmd_sat %u\n", (unsigned)cmd_sat[0]);
        printf("blue_hue_step %u\n", (unsigned)raw_hue[0]);
        printf("blue_hue_draw %u %u\n", (unsigned)hue_draw,
               (unsigned)(hue_draw * CIRNO_HUE_STEPS / CIRNO_HUE_DEGREES));
        printf("blue_hue_min_step %u\n",
               (unsigned)HueFromDegrees(CIRNO_ICY_HUE_MIN_DEG));
        printf("blue_hue_max_step %u\n",
               (unsigned)HueFromDegrees(CIRNO_ICY_HUE_MIN_DEG +
                                        CIRNO_ICY_HUE_SPAN_DEG));
        printf("blue_raw_after_hit %u\n", (unsigned)raw_val_half[0]);
        printf("blue_pixel_after_hit %u\n", pixel_value(0U));
    }

    /* ---- AC-01: the yellow branch ---------------------------------------- */
    {
        uint16_t seed = icy_hit_seed(1, 0U);

        icy_last_led = WS2812_LED_COUNT;
        hit_frame(icy_quiet, seed);
        printf("yellow_sat %u\n", (unsigned)flash_sat[0]);
        printf("yellow_cmd_sat %u\n", (unsigned)cmd_sat[0]);
        printf("yellow_hue_step %u\n", (unsigned)raw_hue[0]);
        printf("yellow_hue_expected %u\n",
               (unsigned)HueFromDegrees(CIRNO_ICY_ACCENT_HUE_DEG));
    }

    /* ---- AC-01: the blue saturation distribution ------------------------- */
    for (index = 0U; index < 40U; ++index) {
        uint16_t seed = icy_hit_seed(0, index);
        uint16_t draw;
        uint16_t expected;

        if (seed == 0U) { continue; }
        draw = (uint16_t)(CIRNO_ICY_SAT_MIN +
                          (draw_at(seed, 1U) % CIRNO_ICY_SAT_WIDTH));
        expected = (draw > 255U) ? 255U : draw;
        icy_last_led = WS2812_LED_COUNT;
        hit_frame(icy_quiet, seed);
        printf("sat_sample %u %u %u %u\n", index,
               (unsigned)flash_sat[0], (unsigned)draw, (unsigned)expected);
    }

    /* ---- AC-01/AC-02: the curve after a hit ------------------------------ */
    {
        uint16_t hit_seed = icy_hit_seed(-1, 0U);

        icy_last_led = WS2812_LED_COUNT;
        hit_frame(icy_quiet, hit_seed);
        printf("curve_raw_after_hit %u\n", (unsigned)raw_val_half[0]);
        printf("curve_sat_after_hit %u\n", (unsigned)flash_sat[0]);
        printf("curve_rsat_after_hit %u\n", (unsigned)raw_sat[0]);

        for (index = 0U; index < 200U; ++index) {
            frame_with_seed(icy_quiet);
            printf("curve %u %u %u %u %u %u\n", index,
                   (unsigned)raw_val_half[0],
                   (unsigned)flash_sat[0],
                   (unsigned)raw_sat[0],
                   (unsigned)flare_phase,
                   (unsigned)cmd_val[0]);
        }
    }

    /* ---- AC-02: icy sub-mode B holds the level its hit drew -------------- */
    {
        uint16_t width = (uint16_t)(icy_flare_table[LEVEL] -
                                    icy_base_table[LEVEL]);
        uint16_t seed_mid = level_hit_seed(CIRNO_ICY_B_FLARE_ODDS, width,
                                           (unsigned)(width / 2U));
        uint16_t seed_top = level_hit_seed(CIRNO_ICY_B_FLARE_ODDS, width,
                                           (unsigned)(width - 1U));
        uint16_t quiet = icy_quiet;

        LED_Animation_SetPattern(LED_PATTERNICY_STEPPED);
        step_frames(4U);
        printf("icy_b_pattern %u\n", (unsigned)LED_Animation_Pattern());
        printf("icy_b_width %u\n", (unsigned)width);
        printf("icy_b_floor %u\n", (unsigned)icy_base_table[LEVEL]);
        printf("icy_b_mid_expected %u\n",
               (unsigned)(icy_base_table[LEVEL] +
                          (draw_at(seed_mid, 1U) % width)));
        printf("icy_b_top_expected %u\n",
               (unsigned)(icy_base_table[LEVEL] +
                          (draw_at(seed_top, 1U) % width)));

        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed_mid);
        printf("icy_b_mid_raw %u\n", (unsigned)raw_val_half[0]);
        printf("icy_b_mid_last %u\n", (unsigned)icy_last_value[0]);
        for (index = 0U; index < 20U; ++index) {
            frame_with_seed(quiet);
            printf("icy_b_hold %u %u\n", index, (unsigned)raw_val_half[0]);
        }

        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed_top);
        printf("icy_b_top_raw %u\n", (unsigned)raw_val_half[0]);
        printf("icy_b_top_last %u\n", (unsigned)icy_last_value[0]);
    }

    /* ---- AC-03: STAR-A keeps fading -------------------------------------- */
    {
        uint16_t quiet;
        uint16_t seed;

        LED_Animation_SetPattern(LED_PATTERN_STAR);
        step_frames(10U);

        quiet = star_quiet_seed(star_odds_table[LEVEL]);
        seed = star_hit_seed(star_odds_table[LEVEL], 0U);

        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed);
        printf("star_a_raw_after_hit %u\n", (unsigned)raw_val_half[0]);
        printf("star_a_pixel_after_hit %u\n", pixel_value(0U));
        for (index = 0U; index < 8U; ++index) {
            frame_with_seed(quiet);
            printf("star_a %u %u\n", index, (unsigned)raw_val_half[0]);
        }
    }

    /* ---- AC-03: STAR-B holds, then replaces ------------------------------ */
    {
        uint16_t width = (uint16_t)(star_twinkle_table[LEVEL] -
                                    star_base_table[LEVEL]);
        uint16_t seed_zero = star_hit_seed(CIRNO_STAR_HOLD_ODDS, 0U);
        uint16_t seed_mid = star_hit_seed(CIRNO_STAR_HOLD_ODDS,
                                          (unsigned)(width / 2U));
        uint16_t seed_top = star_hit_seed(CIRNO_STAR_HOLD_ODDS,
                                          (unsigned)(width - 1U));
        uint16_t quiet = star_quiet_seed(CIRNO_STAR_HOLD_ODDS);

        LED_Animation_SetPattern(LED_PATTERN_STAR_B);
        step_frames(10U);
        printf("star_b_pattern %u\n", (unsigned)LED_Animation_Pattern());
        printf("star_b_width %u\n", (unsigned)width);
        printf("star_b_zero_expected %u\n",
               (unsigned)(star_base_table[LEVEL] +
                          (draw_at(seed_zero, 1U) % width)));
        printf("star_b_mid_expected %u\n",
               (unsigned)(star_base_table[LEVEL] +
                          (draw_at(seed_mid, 1U) % width)));
        printf("star_b_top_expected %u\n",
               (unsigned)(star_base_table[LEVEL] +
                          (draw_at(seed_top, 1U) % width)));

        /* The bottom of the range is reachable, which matters because a zero
         * level would make the hold indistinguishable from doing nothing. */
        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed_zero);
        printf("star_b_zero_raw %u\n", (unsigned)raw_val_half[0]);
        printf("star_b_zero_hold %u\n", (unsigned)star_hold_value[0]);

        /* A mid-range level is what the hold is measured on. */
        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed_mid);
        printf("star_b_mid_raw %u\n", (unsigned)raw_val_half[0]);
        printf("star_b_mid_hold %u\n", (unsigned)star_hold_value[0]);
        printf("star_b_mid_pixel %u\n", pixel_value(0U));

        printf("star_b_sat_draw %u\n", 210U + draw_at(seed_mid, 2U) % 120U);
        printf("star_b_sat_hit %u\n", (unsigned)raw_sat[0]);
        printf("star_b_sat_target %u\n", (unsigned)cmd_sat[0]);
        printf("star_b_hue %u\n", (unsigned)raw_hue[0]);
        printf("star_b_hue_expected %u\n", (unsigned)HueFromDegrees(
            (draw_at(seed_mid, 3U) % 100U >= 95U)
                ? 140U + draw_at(seed_mid, 4U) % 110U
                : 30U + draw_at(seed_mid, 4U) % 30U));
        for (index = 0U; index < 24U; ++index) {
            frame_with_seed(quiet);
            printf("star_b_hold %u %u %u %u %u %u\n", index,
                   (unsigned)raw_val_half[0], (unsigned)star_hold_value[0],
                   (unsigned)raw_sat[0], (unsigned)cmd_sat[0],
                   (unsigned)flare_phase);
        }

        /* The next hit replaces the held level, and the frames after it must
         * hold the new one rather than fall back to the old. */
        icy_last_led = WS2812_LED_COUNT;
        hit_frame(quiet, seed_top);
        printf("star_b_top_raw %u\n", (unsigned)raw_val_half[0]);
        printf("star_b_top_hold %u\n", (unsigned)star_hold_value[0]);
        for (index = 0U; index < 8U; ++index) {
            frame_with_seed(quiet);
            printf("star_b_replaced %u %u\n", index,
                   (unsigned)raw_val_half[0]);
        }
    }

    /* ---- AC-03: the skirt cycle is still icy A -> icy B -> gaming -------- */
    {
        uint8_t seen[6];
        unsigned n = 0U;

        LED_Animation_SetPattern(LED_PATTERN_STAR_B);
        seen[n++] = LED_Animation_Pattern();
        for (index = 0U; index < 4U; ++index) {
            LED_Animation_NextPattern();
            seen[n++] = LED_Animation_Pattern();
        }
        for (index = 0U; index < n; ++index) {
            printf("cycle_step %u %u\n", index, (unsigned)seen[index]);
        }
        printf("mode_icy_a %u\n", (unsigned)LED_PATTERNICY);
        printf("mode_icy_b %u\n", (unsigned)LED_PATTERNICY_STEPPED);
        printf("mode_gaming %u\n", (unsigned)LED_PATTERN_GAMING);
        printf("mode_star_b %u\n", (unsigned)LED_PATTERN_STAR_B);
        printf("pattern_count %u\n", (unsigned)LED_PATTERN_COUNT);
    }

    /* ---- the 50 Hz gate must stay scoped to the icy style ----------------- */
    {
        LED_Animation_SetPattern(LED_PATTERNICY);
        LED_Animation_SetMenu(0U, 0U, 0x7U);
        step_frames(4U);
        LED_Animation_SetMenu(1U, 0U, 0x7U);
        for (index = 0U; index < 6U; ++index) {
            frame_with_seed(icy_quiet);
            printf("menu %u %u %u\n", index,
                   (unsigned)raw_val_half[1], (unsigned)reference_chase);
        }
        LED_Animation_SetMenu(0U, 0U, 0x7U);
    }

    /* ---- a level change must not carry either hold across ---------------- */
    {
        printf("base_level_0 %u\n", (unsigned)icy_base_table[0]);
        printf("base_level_3 %u\n", (unsigned)icy_base_table[3]);

        LED_Animation_SetPattern(LED_PATTERN_STAR_B);
        step_frames(4U);
        icy_last_led = WS2812_LED_COUNT;
        /* A non-zero held level, or "was it reset" would be unanswerable. */
        frame_with_seed(star_hit_seed(CIRNO_STAR_HOLD_ODDS,
                                      (unsigned)(star_twinkle_table[LEVEL] -
                                                 star_base_table[LEVEL] - 1U)));

        LED_Animation_SetBrightness(3U);
        printf("level3_icy_last %u\n", (unsigned)icy_last_value[0]);
        printf("level3_star_hold %u\n", (unsigned)star_hold_value[0]);
        LED_Animation_SetBrightness(1U);
        printf("level1_icy_last %u\n", (unsigned)icy_last_value[0]);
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


def _source_define(name, path):
    with open(path, "r", encoding="utf-8") as handle:
        match = re.search(r"#define\s+%s\s+(\d+)U" % name, handle.read())
    if match is None:
        raise AssertionError("%s not found in %s" % (name, path))
    return int(match.group(1))


class IcyStarTest(unittest.TestCase):
    """AC-01..AC-03, all read from one deterministic harness run."""

    @classmethod
    def setUpClass(cls):
        cc = _cc()
        if cc is None:
            raise unittest.SkipTest("no host C compiler on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="led_icy_star_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)
        # Only the vendor header is faked: ws2812.h and backlight.h are real,
        # self-contained project headers and the harness has to satisfy their
        # prototypes exactly.
        for name, body in (("ch32v20x.h", STUB_CH32V20X),):
            with open(os.path.join(stub_dir, name), "w", encoding="utf-8") as h:
                h.write(body)

        harness = os.path.join(cls.tmp, "harness.c")
        with open(harness, "w", encoding="utf-8") as h:
            h.write(HARNESS)

        exe = os.path.join(cls.tmp, "harness")
        result = subprocess.run(
            [cc, "-O0", "-g", "-I", stub_dir, "-I", DAP_DIR, "-o", exe, harness],
            capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError("failed to build the icy/star harness:\n%s"
                                 % result.stderr[-6000:])

        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError("icy/star harness failed:\n%s" % run.stderr)

        cls.scalars = {}
        cls.rows = {}
        for line in run.stdout.splitlines():
            parts = line.split()
            if not parts:
                continue
            if len(parts) == 2:
                cls.scalars[parts[0]] = int(parts[1])
            else:
                cls.rows.setdefault(parts[0], []).append(
                    [int(value) for value in parts[1:]])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp", ""), ignore_errors=True)

    def value(self, key):
        self.assertIn(key, self.scalars, "harness did not report %r" % key)
        return self.scalars[key]

    def rowset(self, key):
        self.assertIn(key, self.rows, "harness did not report rows %r" % key)
        return self.rows[key]

    def base_half(self):
        return self.value("base_level") * 2

    def curve(self):
        """The chase run, cut where the value first settles on the base.

        The tail after that is a flat line by definition (the chase has nothing
        left to move), and including it would drown every motion assertion.
        """
        rows = self.rowset("curve")
        base = self.base_half()
        cut = len(rows)
        for position, row in enumerate(rows):
            if row[1] <= base:
                cut = position + 1
                break
        return rows[:cut]

    # ---- AC-01 -----------------------------------------------------------

    def test_blue_flare_saturation_is_the_clamped_reference_draw(self):
        """Blue: random(210,330) into float S[], clamped to 255 by update().

        The repository used to claim S[] was uint8_t and that 256..329 wrapped
        to 0..73 (a nearly-white flare). MoePCB.h declares it float, so the wrap
        never happens and the top of the range is *pinned* at 255.
        """
        drawn = self.value("blue_sat_draw")
        self.assertGreaterEqual(drawn, 210,
                                "random(210,330) must never draw below 210")
        self.assertLessEqual(drawn, 329,
                             "random(210,330) must never draw 330 -- the range "
                             "is max-exclusive")
        expected = 255 if drawn > 255 else drawn
        self.assertEqual(self.value("blue_sat_expected"), expected)
        self.assertEqual(self.value("blue_sat"), expected,
                         "the commanded saturation must be %d, not %d: no "
                         "eight-bit wrap, the clamp is the reference's"
                         % (expected, self.value("blue_sat")))

    def test_the_drawn_pixel_follows_the_half_level_state(self):
        """The pixel is the state's floor value, so the curve is what is drawn."""
        self.assertEqual(self.value("blue_pixel_after_hit"),
                         self.value("blue_raw_after_hit") // 2)

    def test_icy_sub_mode_b_is_selectable(self):
        self.assertEqual(self.value("icy_b_pattern"), self.value("mode_icy_b"))

    def test_blue_saturation_is_what_the_reference_would_hold(self):
        """The flare's saturation reaches the actual layer on the hit frame.

        The reference writes S_raw = S there, so a flare arrives coloured
        instead of climbing at the chase's one tenth per frame.
        """
        self.assertEqual(self.value("blue_rsat"), self.value("blue_sat"),
                         "S_raw must be assigned S on the hit (got %d for a "
                         "commanded %d)"
                         % (self.value("blue_rsat"), self.value("blue_sat")))
        self.assertEqual(self.value("blue_cmd_sat"), self.value("blue_sat"),
                         "the rendered saturation must be the flare's, not the "
                         "resting band's")

    def test_blue_saturation_distribution_never_wraps_or_falls_below_210(self):
        """Across 40 forced hits nothing may land under 210, and 255 must appear.

        A uint8_t truncation would put ~62% of the draws in 0..73 -- below the
        floor and at the wrong end of the scale. This is the assertion that
        would have caught the misreading.
        """
        samples = self.rowset("sat_sample")
        self.assertGreaterEqual(len(samples), 20, "too few samples to judge")
        sats = [row[1] for row in samples]
        draws = [row[2] for row in samples]
        self.assertGreaterEqual(min(sats), 210,
                                "a flare landed at saturation %d: the draw was "
                                "narrowed to eight bits somewhere" % min(sats))
        self.assertLessEqual(max(sats), 255)
        self.assertIn(255, sats,
                      "no draw clamped to 255: the clamp is not being applied")
        self.assertTrue(any(draw > 255 for draw in draws),
                        "the sample never exercised the clamp")
        for row in samples:
            expected = 255 if row[2] > 255 else row[2]
            self.assertEqual(row[1], expected,
                             "draw %d must give saturation %d, got %d"
                             % (row[2], expected, row[1]))

    def test_blue_hue_is_drawn_from_a_max_exclusive_range(self):
        """random(140,250) excludes 250, so the hue stops at 249 degrees."""
        self.assertGreaterEqual(self.value("blue_hue_step"),
                                self.value("blue_hue_min_step"))
        self.assertLess(self.value("blue_hue_step"),
                        self.value("blue_hue_max_step"),
                        "the hue reached 250 degrees: the range was made "
                        "inclusive")
        degrees, step = self.rowset("blue_hue_draw")[0]
        self.assertGreaterEqual(degrees, 140)
        self.assertLess(degrees, 250)
        self.assertEqual(self.value("blue_hue_step"), step,
                         "the commanded hue must be the drawn one")

    def test_yellow_branch_is_the_accent_at_hue_42_and_saturation_180(self):
        self.assertEqual(self.value("yellow_sat"), self.value("accent_sat"))
        self.assertEqual(self.value("yellow_cmd_sat"), self.value("accent_sat"))
        self.assertEqual(self.value("yellow_hue_step"),
                         self.value("yellow_hue_expected"))
        self.assertNotEqual(self.value("yellow_hue_step"),
                            self.value("blue_hue_step"),
                            "the two branches must be mutually exclusive")

    def test_saturation_target_steps_three_per_reference_frame(self):
        """icy() decays S[] by 3, above its sub-mode branches, for both modes."""
        rows = self.rowset("curve")
        self.assertGreater(len(rows), 20)
        previous = self.value("curve_sat_after_hit")
        self.assertGreater(previous, 180,
                           "the sample must start from a real flare (%d)"
                           % previous)
        for index, _value, sat, _rsat, phase, _cmd in rows:
            if phase == 1:
                expected = previous - 3 if previous > 3 else 0
            else:
                expected = previous   # the frame between keeps the state
            self.assertEqual(sat, expected,
                             "frame %d: commanded saturation %d, expected %d "
                             "(reference frame %d)"
                             % (index, sat, expected, phase))
            previous = sat

    def test_actual_saturation_follows_at_one_tenth_and_never_undershoots(self):
        """S_raw chases S[] at 1/10 down to the board's resting saturation.

        The floor is this board's deliberate deviation: its standby colour is a
        saturated cyan band, while the reference rests at white (S 0).
        """
        base_sat = self.value("base_saturation")
        expected = previous = self.value("curve_rsat_after_hit")
        self.assertEqual(self.value("rest_cmd_sat"), base_sat)
        for index, _value, target, actual, phase, _cmd in self.rowset("curve"):
            if phase:
                expected += (max(target, base_sat) - expected) / 10
            else:
                self.assertEqual(actual, previous, index)
            self.assertGreaterEqual(actual, base_sat, index)
            self.assertLessEqual(abs(actual - int(expected)), 1, index)
            previous = actual

    # ---- AC-02 -----------------------------------------------------------

    def test_the_hit_lands_on_the_flare_level_and_then_chases(self):
        """V_raw = V on the hit, then the reference's (V - V_raw)/30 per frame.

        Compare with the floating-point reference in half-level units.
        """
        base = self.base_half()
        expected = self.value("flare_level") * 2
        self.assertEqual(self.value("curve_raw_after_hit"), expected)
        for index, value, _sat, _rsat, phase, _cmd in self.rowset("curve"):
            if phase:
                expected = (expected + (base - expected) / 30
                            if expected >= 32 else max(base, expected - 1))
            self.assertLessEqual(abs(value - int(expected)), 1, index)

    def test_the_curve_sits_on_the_reference_time_constant(self):
        """About half of the gap must be left after 21 reference frames.

        tau is 30 frames at 50 Hz, so 30 * ln 2 = 20.8 reference frames is the
        half-life. A curve that ran at the board's 100 Hz would be at a quarter
        of the gap by then and would fail the lower bound.
        """
        base_half = self.base_half()
        start = self.value("curve_raw_after_hit")
        gap0 = start - base_half
        self.assertGreater(gap0, 100, "the sample must start well above the base")

        reference_frames = 0
        at_21 = None
        for _index, value, _sat, _rsat, phase, _cmd in self.rowset("curve"):
            if phase == 1:
                reference_frames += 1
                if reference_frames == 21:
                    at_21 = value
                    break
        self.assertIsNotNone(at_21, "the run did not reach 21 reference frames")
        ratio = (at_21 - base_half) / gap0
        self.assertLess(ratio, 0.65,
                        "%.0f%% of the gap is left after 21 reference frames: "
                        "the chase is slower than the reference's /30"
                        % (100.0 * ratio))
        self.assertGreater(ratio, 0.30,
                           "only %.0f%% of the gap is left after 21 reference "
                           "frames: the chase is faster than the reference's "
                           "/30" % (100.0 * ratio))

    def test_the_value_is_stepped_once_per_two_output_frames(self):
        """The 100 Hz board must not halve the reference's 50 Hz time constant."""
        previous = self.value("curve_raw_after_hit")
        holds = 0
        moves = 0
        for index, value, _sat, _rsat, phase, _cmd in self.curve():
            if phase == 1:
                self.assertLessEqual(value, previous, index)
                moves += value < previous
            else:
                self.assertEqual(value, previous,
                                 "the frame between two reference frames moved "
                                 "the value (%d -> %d): the icy chase is "
                                 "running at 100 Hz" % (previous, value))
                holds += 1
            previous = value
        self.assertGreater(holds, 10, "the run did not cover the hold frames")
        self.assertGreater(moves, 10, "the run did not cover reference frames")
        self.assertLessEqual(abs(holds - len(self.curve()) // 2), 1)

    def test_below_v16_the_value_steps_half_a_level(self):
        """The reference's fixed half-step near black, in the half-level state."""
        base_half = self.base_half()
        tail = [(row[1], row[4]) for row in self.rowset("curve")
                if row[1] < 32]
        self.assertGreater(len(tail), 20,
                           "the run did not reach the V_raw < 16 tail (%d "
                           "samples)" % len(tail))
        previous = None
        for value, phase in tail:
            if previous is not None and phase == 1 and previous > base_half:
                self.assertEqual(previous - value, 1,
                                 "below V_raw 16 the step must be one "
                                 "half-level per reference frame (%d -> %d)"
                                 % (previous, value))
            previous = value
        self.assertEqual(self.rowset("curve")[-1][1], base_half,
                         "the flare must settle exactly on the resting level")

    def test_the_chase_target_stays_at_the_resting_level(self):
        """V[led] = icy_brightnessTable[_brightness], every reference frame."""
        base = self.value("base_level")
        for index, _value, _sat, _rsat, _phase, cmd in self.rowset("curve"):
            self.assertEqual(cmd, base,
                             "frame %d: the chase target drifted to %d"
                             % (index, cmd))

    # ---- AC-03 -----------------------------------------------------------

    def test_icy_sub_mode_b_holds_the_level_its_hit_drew(self):
        """icy B assigns V_raw = V_last on every miss, so the flare freezes.

        The level is drawn from base..twinkle (max-exclusive) rather than always
        taking the top, which is the other half of the reference's sub-mode B.
        """
        base = self.value("icy_b_floor")
        width = self.value("icy_b_width")
        self.assertEqual(width,
                         self.value("flare_level") - base,
                         "sub-mode B draws from base..twinkle")
        self.assertEqual(self.value("icy_b_mid_expected"),
                         base + width // 2)
        self.assertEqual(self.value("icy_b_top_expected"),
                         self.value("flare_level") - 1,
                         "the top of the range must be unreachable -- an "
                         "inclusive draw would allow %d"
                         % self.value("flare_level"))
        self.assertEqual(self.value("icy_b_mid_last"),
                         self.value("icy_b_mid_expected"),
                         "V_last must record the level the hit drew")
        raw = self.value("icy_b_mid_raw")
        target = self.value("icy_b_mid_expected") * 2
        self.assertLessEqual(abs(raw - target), target // 8,
                             "the hit must land within a chase step of the "
                             "drawn level (raw %d, level %d)" % (raw, target))
        rows = self.rowset("icy_b_hold")
        self.assertGreater(len(rows), 10)
        plateau = int(target + (base * 2 - target) / 30)
        for index, value in rows:
            self.assertEqual(value, raw if index == 0 else plateau, index)
        self.assertEqual(self.value("icy_b_top_last"),
                         self.value("icy_b_top_expected"))

    def test_star_a_still_fades(self):
        """STAR-A: struck at the twinkle level, then faded by the shared chase."""
        twinkle = self.value("star_twinkle")
        self.assertEqual(self.value("star_a_raw_after_hit"), twinkle * 2,
                         "a struck point must land on the twinkle level")
        self.assertEqual(self.value("star_a_pixel_after_hit"), twinkle)
        previous = twinkle * 2
        for index, value in self.rowset("star_a"):
            self.assertLess(value, previous,
                            "frame %d did not fade (%d -> %d): STAR-A is the "
                            "sub-mode that must not change"
                            % (index, previous, value))
            previous = value

    def test_star_b_is_separately_selectable(self):
        self.assertEqual(self.value("star_b_pattern"), self.value("mode_star_b"))
        self.assertEqual(self.value("pattern_count"), 7,
                         "LED_PATTERN_STAR_B must be an added mode, not a "
                         "replacement for an existing one")

    def test_star_b_draws_from_base_up_to_but_not_including_twinkle(self):
        """random(base, twinkle) is max-exclusive, so the top is twinkle-1."""
        width = self.value("star_b_width")
        twinkle = self.value("star_twinkle")
        self.assertEqual(width, twinkle - self.value("star_base"))
        self.assertEqual(self.value("star_b_zero_expected"), 0,
                         "the bottom of the range must be reachable")
        self.assertEqual(self.value("star_b_zero_hold"), 0)
        self.assertEqual(self.value("star_b_mid_expected"), width // 2)
        self.assertEqual(self.value("star_b_mid_hold"), width // 2,
                         "the drawn level must be the one the hit landed on")
        self.assertEqual(self.value("star_b_top_expected"), twinkle - 1)
        self.assertEqual(self.value("star_b_top_hold"), twinkle - 1,
                         "the top of the range must be unreachable -- an "
                         "inclusive draw would allow %d" % twinkle)
        self.assertEqual(self.value("star_b_mid_raw"),
                         self.value("star_b_mid_hold") * 2,
                         "a mid-level point must sit at its own value")
        self.assertEqual(self.value("star_b_mid_pixel"), width // 2)

    def test_star_b_restores_then_chases_to_its_plateau(self):
        held = self.value("star_b_mid_hold")
        self.assertGreater(held, 2)
        self.assertLess(held, 16)
        for index, value, hold, *_ in self.rowset("star_b_hold"):
            self.assertEqual(value, held * 2 - (index != 0), index)
            self.assertEqual(hold, held)

    def test_star_b_saturation_chases_on_reference_frames(self):
        draw = self.value("star_b_sat_draw")
        expected = min(255, draw + (180 - draw) / 10)
        previous = self.value("star_b_sat_hit")
        self.assertEqual(previous, int(expected))
        self.assertEqual(self.value("star_b_sat_target"), 180)
        self.assertEqual(self.value("star_b_hue"), self.value("star_b_hue_expected"))
        target = 180
        for index, _value, _hold, sat, actual_target, phase in self.rowset("star_b_hold"):
            if phase:
                target -= 3
                expected += (target - expected) / 10
            else:
                self.assertEqual(sat, previous, index)
            self.assertEqual(actual_target, target, index)
            self.assertLessEqual(abs(sat - int(expected)), 1, index)
            previous = sat

    def test_a_later_hit_replaces_the_held_level(self):
        top = self.value("star_b_top_expected")
        self.assertNotEqual(top, self.value("star_b_mid_hold"),
                            "the two forced hits must draw different levels")
        self.assertEqual(self.value("star_b_top_raw"), top * 2,
                         "the new hit must land on its own level")
        for index, value in self.rowset("star_b_replaced"):
            plateau = top * 2 * 29 // 30
            self.assertEqual(value, top * 2 if index == 0 else plateau, index)

    def test_the_skirt_cycle_is_still_three_states(self):
        """icy A -> icy B -> gaming -> icy A; STAR-B is not in the cycle."""
        steps = [row[1] for row in self.rowset("cycle_step")]
        self.assertEqual(steps, [
            self.value("mode_star_b"),
            self.value("mode_icy_a"),
            self.value("mode_icy_b"),
            self.value("mode_gaming"),
            self.value("mode_icy_a"),
        ])

    def test_the_odds_are_the_reference_ones(self):
        self.assertEqual(self.value("star_hold_odds"), 50,
                         "twinklestar sub-mode B rolls 1 in 50")
        self.assertEqual(self.value("icy_odds"), 200)
        self.assertEqual(self.value("icy_b_odds"), 50)

    def test_a_level_change_does_not_carry_a_hold_across(self):
        """Both sub-mode B holds are absolute levels, like the old flash[].

        The bench lesson behind `LED_Animation_SetBrightness` resetting flash[]
        applies unchanged: a held point would otherwise keep the previous level's
        absolute brightness and the strip's resting picture would stop matching
        the selected level.
        """
        self.assertEqual(self.value("level3_icy_last"),
                         self.value("base_level_3"))
        self.assertEqual(self.value("level3_star_hold"),
                         self.value("star_base"))
        self.assertEqual(self.value("level1_icy_last"),
                         self.value("base_level"))
        self.assertNotEqual(self.value("base_level_3"),
                            self.value("base_level_0"),
                            "the two levels must differ for this to mean "
                            "anything")

    # ---- the 50 Hz gate must stay scoped to the icy style -----------------

    def test_the_menu_chase_still_runs_every_frame(self):
        """With the menu open the icy style does not advance, so nothing is held.

        This is the regression the gate could cause: AdvanceIcyMode() is not
        called while the menu owns the strip, so the ordinary per-frame chase
        has to run there or the menu would ease in at half speed.
        """
        previous = None
        for index, value, hold in self.rowset("menu"):
            self.assertEqual(hold, 0,
                             "frame %d: the icy hold flag leaked into a menu "
                             "frame" % index)
            if previous is not None:
                self.assertGreater(value, previous,
                                   "the menu's chase stood still (%d -> %d)"
                                   % (previous, value))
            previous = value


if __name__ == "__main__":
    unittest.main()
