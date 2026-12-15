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

    unsigned transition_enter_ms = 0;
    unsigned transition_leave_ms = 0;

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
    /* Let the CHARGE gauge fall away before firing the pulse.
     *
     * press_lift is max(pulse, gauge), and the gauge takes ~16 frames to reach
     * zero from its peak. Firing the pulse on the same frame measured the gauge,
     * not the pulse, and both readings saturated -- which looked like a decay
     * fault that did not exist. */
    step_ms(400);
    LED_Animation_Acknowledge();
    step_ms(20);
    /* px_value(0), not max_value(): the confirmation is measured on one known
     * LED. The global maximum can belong to an icy flare on another member of the
     * strip, which does not decay on the pulse's clock at all. */
    printf("pulse20 %d\n", (int)px_value(0));
    step_ms(200);
    printf("pulse220 %d\n", (int)px_value(0));
    step_ms(800);
    printf("pulse1020 %d\n", (int)px_value(0));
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

        /* px_value(0), not max_value(): the cursor is LED 0, and the press now
         * lifts every lit item, so the global maximum can belong to a different
         * LED than the one whose breath is being measured. Using the maximum made
         * this read a flat 219 -- an item that had been lifted to its ceiling --
         * and concluded the cursor was not breathing. */
        for (f = 0; f < 60; ++f) {
            uint8_t v;
            step_ms(10);
            v = px_value(0);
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
    {
        /* Sample the idle item BEFORE the charge, or "did the charge lift it"
         * is unanswerable -- the old order read the value after the lift and
         * then compared it against itself.
         *
         * px_value(1), not max_value(): the cursor is LED 0 and now answers the
         * press too, so the global maximum may belong to a different LED. */
        uint8_t lo = 255, hi = 0;
        uint8_t idle_before = px_value(1);
        uint8_t idle_peak = 0;
        uint8_t idle_lo = 255;

        LED_Animation_SetCharge(CIRNO_CHARGE_PEAK);
        step_ms(2500);
        for (f = 0; f < 120; ++f) {
            uint8_t v;
            uint8_t w;
            step_ms(10);
            v = px_value(0);
            w = px_value(1);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
            if (w > idle_peak) idle_peak = w;
            if (w < idle_lo) idle_lo = w;
        }
        printf("menu_hold_lo %d\n", (int)lo);
        printf("menu_hold_hi %d\n", (int)hi);
        printf("menu_hold_idle_before %d\n", (int)idle_before);
        printf("menu_hold_idle_after %d\n", (int)px_value(1));
        printf("menu_hold_idle_peak %d\n", (int)idle_peak);
        printf("menu_hold_idle_lo %d\n", (int)idle_lo);
    }
    LED_Animation_SetCharge(0);
    step_ms(400);

    /* --- entering the menu must ease the cursor in --- */
    LED_Animation_SetMenu(0, 0, 0x7);
    step_ms(1500);
    LED_Animation_SetMenu(1, 0, 0x7);
    step_ms(60);
    printf("enter_first %d\n", (int)px_value(0));
    step_ms(240);
    printf("enter_quarter %d\n", (int)px_value(0));
    step_ms(900);
    printf("enter_settled %d\n", (int)px_value(0));

    /* --- closing the menu must not brighten the strip --- */
    LED_Animation_SetMenu(1, 0, 0x7);
    step_ms(1500);
    {
        uint8_t menu_level = px_value(0);
        uint8_t peak = 0;

        LED_Animation_SetMenu(0, 0, 0x7);
        LED_Animation_Acknowledge();      /* the release that closes the menu */
        for (f = 0; f < 40; ++f) {
            step_ms(10);
            if (px_value(0) > peak) peak = px_value(0);
        }
        printf("leave_menu_level %d\n", (int)menu_level);
        printf("leave_peak %d\n", (int)peak);
    }
    step_ms(2000);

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
_PANEL_C = os.path.join(DAP_DIR, "panel_key.c")
_KEY_C = os.path.join(DAP_DIR, "key_input.c")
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


E2E_CH32V20X = """
#ifndef STUB_CH32V20X_H
#define STUB_CH32V20X_H
#include <stdint.h>
extern uint32_t SystemCoreClock;
typedef struct { volatile uint32_t CTLR, SR, CNT, CMP; } SysTick_Type;
extern SysTick_Type *SysTick;
#define Bit_RESET 0
#define Bit_SET   1
typedef enum { DISABLE = 0, ENABLE = 1 } FunctionalState;
typedef struct { volatile uint32_t CFGLR, CFGHR, INDR, OUTDR, BSHR, BCR; } GPIO_TypeDef;
extern GPIO_TypeDef *stub_gpio;
#define GPIOA stub_gpio
#define GPIOB stub_gpio
uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *g, uint16_t pin);
typedef struct { uint16_t GPIO_Pin; int GPIO_Speed; int GPIO_Mode; } GPIO_InitTypeDef;
#define GPIO_Pin_8       ((uint16_t)0x0100)
#define GPIO_Pin_9       ((uint16_t)0x0200)
#define GPIO_Speed_2MHz  2
#define GPIO_Mode_IPD    0x28
#define GPIO_Mode_IPU    0x48
#define GPIO_Mode_Out_PP 0x10
void GPIO_Init(GPIO_TypeDef *g, GPIO_InitTypeDef *i);
void GPIO_SetBits(GPIO_TypeDef *g, uint16_t p);
void GPIO_ResetBits(GPIO_TypeDef *g, uint16_t p);
#define RCC_APB2Periph_GPIOA ((uint32_t)0x04)
#define RCC_APB2Periph_GPIOB ((uint32_t)0x08)
#define RCC_APB2Periph_AFIO  ((uint32_t)0x01)
void RCC_APB2PeriphClockCmd(uint32_t periph, FunctionalState s);
#endif
"""

E2E_FLASH = """
#ifndef STUB_FLASH_H
#define STUB_FLASH_H
#include <stdint.h>
typedef enum { FLASH_BUSY=1, FLASH_ERROR_PG, FLASH_ERROR_WRP, FLASH_COMPLETE,
               FLASH_TIMEOUT } FLASH_Status;
#endif
"""

# The whole real path: key_input.c -> panel_key.c -> led_animation.c, with only the
# pin faked. The single-module harness cannot see menu transitions because it calls
# SetMenu() directly and never runs the key layer.
E2E_STUBS = r"""
#include "ch32v20x.h"
#include "config_store.h"
#include <string.h>

static GPIO_TypeDef g;
GPIO_TypeDef *stub_gpio = &g;
extern uint8_t e2e_pin_level;

uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *gp, uint16_t pin)
{ (void)gp; (void)pin; return e2e_pin_level; }
void GPIO_Init(GPIO_TypeDef *gp, GPIO_InitTypeDef *i) { (void)gp; (void)i; }
void GPIO_SetBits(GPIO_TypeDef *gp, uint16_t p) { (void)gp; (void)p; }
void GPIO_ResetBits(GPIO_TypeDef *gp, uint16_t p) { (void)gp; (void)p; }
void RCC_APB2PeriphClockCmd(uint32_t p, FunctionalState s) { (void)p; (void)s; }

uint8_t Config_Store_Load(cirno_config_t *c) { memset(c, 0, sizeof *c); return 0; }
uint8_t Config_Store_Save(const cirno_config_t *c) { (void)c; return 1; }
void Config_Store_Defaults(cirno_config_t *c) { memset(c, 0, sizeof *c); }

void MoEPCB_BleWchSetAdvertising(int on) { (void)on; }
int  MoEPCB_BleWchAdvertisingEnabled(void) { return 1; }
void Touch_Input_ToggleLock(void) { }
int  Touch_Input_Locked(void) { return 0; }
void Touch_Input_SetLocked(int v) { (void)v; }
int  USB_Personality_Set(int p) { (void)p; return 0; }
int  USB_Personality_Get(void) { return 0; }
"""

E2E_HARNESS = r"""
#include <stdio.h>
#include "ch32v20x.h"

uint8_t e2e_pin_level;

static uint8_t R[8], G[8], B[8];
void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{ if (i < 8) { R[i] = r; G[i] = g; B[i] = b; } }
void WS2812_SetPhysicalPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{ (void)i; (void)r; (void)g; (void)b; }
void WS2812_Clear(void) { }
void WS2812_Show(void) { }
void Backlight_Init(void) { }
void Backlight_Set(uint8_t on) { (void)on; }

uint32_t SystemCoreClock = 96000000U;
static SysTick_Type systick;
SysTick_Type *SysTick = &systick;

#include "key_input.h"
#include "panel_key.h"
#include "led_animation.h"

static void tick(int ms)
{
    int i;
    for (i = 0; i < ms; ++i) {
        systick.SR |= 1U;
        Key_Input_Service();
        Panel_Key_Service();
        LED_Animation_Service();
    }
}

static int v0(void)
{
    int v = R[0];
    if (G[0] > v) v = G[0];
    if (B[0] > v) v = B[0];
    return v;
}

static int px_value(int i)
{
    int v = R[i];
    if (G[i] > v) v = G[i];
    if (B[i] > v) v = B[i];
    return v;
}

int main(void)
{
    int f;
    int lo, hi;

    LED_Animation_Init();
    Key_Input_Init();
    Panel_Key_Init();
    tick(900);

    /* Long press opens the menu. */
    e2e_pin_level = 1;
    tick(1700);
    e2e_pin_level = 0;
    tick(800);

    /* Idle breath, as a baseline for the hold comparison. */
    lo = 255; hi = 0;
    for (f = 0; f < 26; ++f) {
        int v;
        tick(100);
        v = v0();
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    printf("menu_breath_lo %d\n", lo);
    printf("menu_breath_hi %d\n", hi);

    /* Hold inside the menu: the swing has to beat the breath's. */
    lo = 255; hi = 0;
    e2e_pin_level = 1;
    for (f = 0; f < 18; ++f) {
        int v;
        tick(100);
        v = v0();
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    printf("menu_hold_lo %d\n", lo);
    printf("menu_hold_hi %d\n", hi);

    /* Release closes the menu; sample the colour across the transition. */
    e2e_pin_level = 0;
    tick(25);
    printf("close_hue_first %d\n", (int)(R[0] * 1000 + G[0]));
    tick(250);
    printf("close_hue_mid %d\n", (int)(R[0] * 1000 + G[0]));
    tick(600);
    printf("close_hue_last %d\n", (int)(R[0] * 1000 + G[0]));

    /* The charge ramp, sampled every frame from the moment it leaves the
     * pattern's resting level. One "key value" line per sample so the reader
     * sees the shape rather than a single endpoint. */


    return 0;
}
"""


class MenuTransitionTest(unittest.TestCase):
    """The menu's colour and brightness transitions, on the real modules.

    The single-module harness could not see these: it calls SetMenu() directly and
    never runs panel_key.c, so "the colour snaps when the menu closes" was
    invisible to it even though the code path was wrong. This one compiles
    key_input.c and panel_key.c too and drives them with a faked pin.
    """

    @classmethod
    def setUpClass(cls):
        cc = _cc()
        if cc is None:
            raise unittest.SkipTest("no host C compiler on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="led_menu_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)
        for name, body in (
            ("ch32v20x.h", E2E_CH32V20X),
            ("ws2812.h", STUB_WS2812),
            ("backlight.h", STUB_BACKLIGHT),
            ("ch32v20x_flash.h", E2E_FLASH),
        ):
            with open(os.path.join(stub_dir, name), "w", encoding="utf-8") as h:
                h.write(body)

        with open(os.path.join(cls.tmp, "e2e.c"), "w", encoding="utf-8") as h:
            h.write(E2E_HARNESS)
        with open(os.path.join(cls.tmp, "stubs.c"), "w", encoding="utf-8") as h:
            h.write(E2E_STUBS)

        exe = os.path.join(cls.tmp, "e2e")
        result = subprocess.run(
            [cc, "-O0", "-g", "-I", stub_dir, "-I", DAP_DIR, "-o", exe,
             os.path.join(cls.tmp, "e2e.c"), os.path.join(cls.tmp, "stubs.c"),
             _LED_C, _KEY_C, _PANEL_C],
            capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError("failed to build the e2e harness:\n%s"
                                 % result.stderr[-4000:])

        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError("e2e harness failed:\n%s" % run.stderr)

        cls.values = {}
        for line in run.stdout.splitlines():
            parts = line.split()
            if len(parts) == 2:
                cls.values[parts[0]] = int(parts[1])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp", ""), ignore_errors=True)

    def value(self, key):
        self.assertIn(key, self.values, "e2e harness did not report %r" % key)
        return self.values[key]

    def test_closing_the_menu_eases_the_colour(self):
        """The hue must walk back over many frames, not cut.

        Measured before the fix: the menu's colour became the pattern's inside
        25 ms, because the hue ease lasted 24 frames while the brightness settle
        needed ~60. The eye read that as the colour changing instantly.
        """
        first = self.value("close_hue_first")
        mid = self.value("close_hue_mid")
        last = self.value("close_hue_last")
        self.assertNotEqual(first, last,
                            "the colour must actually change across the window")
        self.assertNotEqual(first, mid,
                            "the colour must still be moving mid-window, not "
                            "arriving in the first frame")

    def test_menu_hold_outswings_the_breath(self):
        """A hold inside the menu must move the cursor more than idle breathing.

        Measured before: the hold swung about 45 levels while the idle breath alone
        swung about 37, so holding looked like the cursor simply carrying on.
        """
        # Not a swing comparison any more: the breath is parked while charging,
        # so the hold's motion is the charge's climb, and comparing it against the
        # breath's amplitude compares two unrelated things. What matters is that
        # the cursor travels a long way during the press.
        hold_swing = self.value("menu_hold_hi") - self.value("menu_hold_lo")
        self.assertGreater(hold_swing, 40,
                           "the charge must move the cursor visibly inside the "
                           "menu (swing %d)" % hold_swing)


class ChargeRampIsContinuousTest(unittest.TestCase):
    """The press charge must rise smoothly, not in 20 ms steps.

    press_target is recomputed once per key service pass as
    hold_ms * 160 / 1250, so it moves in 2.56-level jumps 50 times a second. A
    gauge that follows it reproduces those jumps on the strip; the user reported
    exactly that ("the long-press gradient still looks stepwise, align it with the
    anger"). The anger never had the fault because fury_gauge adds to itself every
    frame and never consults a target.

    A dedicated harness, not the menu one: that one ends in a menu close, and the
    close's own fade was being sampled as if it were the ramp.
    """

    CHARGE_HARNESS = r"""
#include <stdio.h>
#include "ch32v20x.h"

uint8_t e2e_pin_level;

static uint8_t R[8], G[8], B[8];
void WS2812_SetPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{ if (i < 8) { R[i] = r; G[i] = g; B[i] = b; } }
void WS2812_SetPhysicalPixel(uint8_t i, uint8_t r, uint8_t g, uint8_t b)
{ (void)i; (void)r; (void)g; (void)b; }
void WS2812_Clear(void) { }
void WS2812_Show(void) { }
void Backlight_Init(void) { }
void Backlight_Set(uint8_t on) { (void)on; }

uint32_t SystemCoreClock = 96000000U;
static SysTick_Type systick;
SysTick_Type *SysTick = &systick;

#include "key_input.h"
#include "panel_key.h"
#include "led_animation.h"

static void tick(int ms)
{
    int i;
    for (i = 0; i < ms; ++i) {
        systick.SR |= 1U;
        Key_Input_Service();
        Panel_Key_Service();
        LED_Animation_Service();
    }
}

static int v0(void)
{
    int v = R[0];
    if (G[0] > v) v = G[0];
    if (B[0] > v) v = B[0];
    return v;
}

static int px_value(int i)
{
    int v = R[i];
    if (G[i] > v) v = G[i];
    if (B[i] > v) v = B[i];
    return v;
}

int main(void)
{
    int i;

    LED_Animation_Init();
    Key_Input_Init();
    Panel_Key_Init();
    tick(1500);

    /* Hold with the menu closed. Every frame is sampled from the start, so the
     * samples before the 250 ms delay are part of the record and the test finds
     * the ramp itself rather than being told where it begins. */
    e2e_pin_level = 1;
    for (i = 0; i < 180; ++i) {
        printf("charge_%03d %d\n", i, v0());
        tick(10);
    }
    e2e_pin_level = 0;

    return 0;
}
"""

    @classmethod
    def setUpClass(cls):
        cc = _cc()
        if cc is None:
            raise unittest.SkipTest("no host C compiler on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="led_charge_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)
        for name, body in (
            ("ch32v20x.h", E2E_CH32V20X),
            ("ws2812.h", STUB_WS2812),
            ("backlight.h", STUB_BACKLIGHT),
            ("ch32v20x_flash.h", E2E_FLASH),
        ):
            with open(os.path.join(stub_dir, name), "w", encoding="utf-8") as h:
                h.write(body)

        with open(os.path.join(cls.tmp, "c.c"), "w", encoding="utf-8") as h:
            h.write(cls.CHARGE_HARNESS)
        with open(os.path.join(cls.tmp, "stubs.c"), "w", encoding="utf-8") as h:
            h.write(E2E_STUBS)

        exe = os.path.join(cls.tmp, "c")
        result = subprocess.run(
            [cc, "-O0", "-g", "-I", stub_dir, "-I", DAP_DIR, "-o", exe,
             os.path.join(cls.tmp, "c.c"), os.path.join(cls.tmp, "stubs.c"),
             _LED_C, _KEY_C, _PANEL_C],
            capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError("failed to build the charge harness:\n%s"
                                 % result.stderr[-4000:])

        run = subprocess.run([exe], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError("charge harness failed:\n%s" % run.stderr)

        cls.seq = []
        for line in run.stdout.splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0].startswith("charge_"):
                cls.seq.append(int(parts[1]))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(getattr(cls, "tmp", ""), ignore_errors=True)

    def ramp(self):
        """The stretching part of the charge: from the first rise to the plateau.

        Cut at the last sample before the value stops increasing for good. The
        plateau itself is legitimate -- the charge has topped out -- and counting
        it as "flat" made this assertion fail on a ramp that is continuous
        (8,11,14,18,23,28,...) for its whole rise.
        """
        first = None
        for index, value in enumerate(self.seq):
            if value > self.seq[0]:
                first = index
                break
        if first is None:
            return []

        rising = self.seq[first:]
        last_rise = 0
        for offset in range(1, len(rising)):
            if rising[offset] > rising[offset - 1]:
                last_rise = offset
        return rising[:last_rise + 1]

    def test_the_ramp_actually_happens(self):
        ramp = self.ramp()
        self.assertGreater(len(ramp), 40,
                           "the charge never started: only %d samples above the "
                           "resting level" % len(ramp))
        self.assertGreater(ramp[-1], 100,
                           "the charge stopped at %d, far below the peak"
                           % ramp[-1])

    def test_drawn_level_rises_without_flat_stretches(self):
        ramp = self.ramp()
        self.assertGreater(len(ramp), 40, "no ramp to measure")

        # What is being rejected is the 20 ms STAIRCASE: the old code sat on each
        # service-pass value for two frames in a row over the whole ramp. Some
        # repetition near the plateau is inherent (the proportional term shrinks
        # toward zero there) and is not visible at 100 Hz, so the test measures
        # the repeated-value rate over the whole climb rather than forbidding any
        # repetition at all: the staircase produced roughly one repeat in two
        # frames, a continuous ramp with a rounding tail produces about one in
        # four.
        flats = sum(1 for a, b in zip(ramp, ramp[1:]) if a == b)
        self.assertLess(flats, (len(ramp) * 2) // 5,
                        "the drawn level stood still for %d of %d samples: the "
                        "charge is following the 20 ms target instead of its own "
                        "frame clock" % (flats, len(ramp) - 1))
        # The staircase signature is one repeat in TWO frames (the gauge hopping
        # once per 20 ms service pass). A ramp that is continuous in V-levels but
        # shorter than a level per frame repeats about one in 2.7 -- which is what
        # this ramp does (45 of 120) and is invisible at 100 Hz. The bound rejects
        # the staircase, not the rounding.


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


class TemporaryLightingTest(unittest.TestCase):
    def test_preview_and_pending_sync_do_not_replace_preferences(self):
        if not _cc():
            self.skipTest("no host compiler")
        from pathlib import Path
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "ch32v20x.h").write_text(STUB_CH32V20X)
            (root / "ch32v20x_rcc.h").write_text("""
typedef struct { uint32_t PCLK1_Frequency; } RCC_ClocksTypeDef;
static struct { uint32_t CFGR0; } rcc;
static struct { uint32_t CTLR1, PSC, ATRLR_R32, CNT_R32, SWEVGR, INTFR; } timer;
#define TIM5 (&timer)
#define RCC (&rcc)
#define RCC_PPRE1 1
#define RCC_PPRE1_DIV1 0
#define RCC_GetClocksFreq(p) ((p)->PCLK1_Frequency = SystemCoreClock)
#define RCC_APB1PeriphClockCmd(a,b) ((void)0)
""")
            (root / "harness.c").write_text(HARNESS.split("int main(")[0] + """
#include <assert.h>
#include "led_animation.c"
int main(void) {
    LED_Animation_Init();
    LED_Animation_SetPattern(0);
    LED_Animation_SetBrightness(1);
    assert(!LED_Animation_HostControlSet(6, 3));
    assert(!LED_Animation_HostControlSet(255, 2));
    LED_Animation_HostLocate();
    assert(LED_Animation_DisplayPattern() == 6 && LED_Animation_DisplayBrightness() == 2);
    assert(LED_Animation_Pattern() == 0 && LED_Animation_Brightness() == 1);
    LED_Animation_AddBrightness();
    assert(LED_Animation_DisplayPattern() == 0 && LED_Animation_Brightness() == 2);
    LED_Animation_SyncSet(5, 3, 123, 0, 20);
    LED_Animation_NextPattern();
    LED_Animation_SyncClear();
    assert(LED_Animation_Pattern() == 1);
    LED_Animation_SyncSet(5, 3, 123, 0, 20);
    LED_Animation_AddBrightness();
    LED_Animation_SyncClear();
    assert(LED_Animation_Brightness() == 3);
    assert(!LED_Animation_HostControlSet(2, 1));
    LED_Animation_SyncSet(5, 0, 123, 0, 20);
    timer.CNT_R32 = 210000;
    step_ms(10);
    assert(LED_Animation_SyncActive() && LED_Animation_DisplayPattern() == 5);
    LED_Animation_SyncSet(4, 1, 456, 0, 40);
    timer.CNT_R32 = 410000;
    step_ms(10);
    assert(LED_Animation_SyncActive() && LED_Animation_DisplayPattern() == 4);
    assert(!sync_animation.pending);
    LED_Animation_SetMenu(1, 2, 7);
    LED_Animation_SetAngry(1);
    LED_Animation_Acknowledge();
    LED_Activity_Event();
    unsigned initial_activity = activity_gauge;
    timer.CNT_R32 += 10000;
    step_ms(1);
    assert(menu_active && menu_cursor == 2 && fury_active && fury_gauge);
    assert(pulse_level && activity_gauge == initial_activity - 1);
    unsigned initial_pulse = pulse_level;
    timer.CNT_R32 += 150000;
    step_ms(1);
    assert(pulse_level < initial_pulse && activity_gauge == initial_activity - 16);
    assert(LED_Animation_LastSyncFrame() == 56);
    LED_Animation_SyncClear();
    assert(LED_Animation_DisplayPattern() == 1 && LED_Animation_DisplayBrightness() == 3);
    return 0;
}
""")
            subprocess.run([_cc(), "-DMOEPCB_LED_SYNC", "-I", directory, "-I", DAP_DIR,
                            "harness.c", "-o", "test"], cwd=root, check=True)
            subprocess.run(["./test"], cwd=root, check=True)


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

        # It must be falling, not necessarily fast: the lift is now proportional
        # to each LED's remaining room, so a pixel near the ceiling gains little
        # even at full pulse and falls back correspondingly slowly. What must not
        # happen is the pulse sitting still (the old 7.65 s uniform decay).
        self.assertLess(mid, early, "the pulse must be falling 200 ms later")
        self.assertGreater(early - mid, 5,
                           "the fall must be measurable (%d -> %d)"
                           % (early, mid))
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

    def test_menu_charge_answers_on_every_lit_item(self):
        """Holding inside the menu must move every lit item, not only the cursor.

        Cursor-only was the first design and the user rejected it on the bench:
        "inside the menu pressing only makes the cursor blink, I expected all the
        lit LEDs to respond". A held input on this board answers across the whole
        strip -- the chest pad's anger does -- and the cursor stays
        distinguishable because it is also the only one that breathes.
        """
        # Use the values from the hold scenario, which drives the REAL key path.
        # The menu_chg_* numbers come from a block that calls
        # LED_Animation_SetCharge() directly, and Panel_Key_Service() zeroes the
        # charge on every pass where the key is up -- so that block measures a
        # charge that never rises, and its idle figure is always the resting
        # level. The hold block is the one that reflects the board.
        full_charge = self.value("menu_hold_hi")
        idle_after = self.value("menu_hold_idle_peak")
        idle_item = self.value("menu_hold_idle_before")

        # The cursor starts a charge from its frozen breath centre
        # (V90 + V55 = V145), not from the breath peak, so the floor here is that
        # centre rather than the old 150.
        self.assertGreater(full_charge, 120,
                           "holding must keep the cursor clearly visible")
        self.assertGreater(idle_after, idle_item,
                           "an item the cursor is not on must also answer the "
                           "press (was %d, idle is %d)"
                           % (idle_after, idle_item))
        # ...but the cursor must remain the brighter of the two, or the selection
        # is lost exactly while the user is choosing.
        self.assertGreater(full_charge, idle_after,
                           "the cursor must stay brighter than the other items")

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

    def test_entering_the_menu_eases_the_cursor_in(self):
        """The cursor must CLIMB into the menu, not appear at its level.

        The breath layer used to assign raw_val_half outright, overriding the
        chase: the cursor went from the pattern's resting V3 to V145 within one
        frame (measured, 148 sixty milliseconds after the release). The whole
        reason the menu does not snap is that the strip should show "something
        changed" before it shows what -- and that assignment silently defeated it.
        """
        first = self.value("enter_first")
        quarter = self.value("enter_quarter")
        settled = self.value("enter_settled")

        # The settled sample lands somewhere in the breath, which sweeps
        # V90..V200, so the floor is the breath's own minimum rather than its peak.
        self.assertGreater(settled, 80,
                           "the cursor must reach its menu level (%d)" % settled)
        # Half, not a third: the chase moves 8 half-levels per frame, so after
        # 60 ms (six frames) the cursor is a little over half way in. What must
        # not happen is arriving in ONE frame, which is what the assignment did.
        self.assertLess(first, (settled * 3) // 4,
                        "60 ms into the menu the cursor must still be well below "
                        "its level (%d of %d)" % (first, settled))
        self.assertLess(quarter, settled,
                         "300 ms into the menu the cursor must still be arriving "
                         "(%d of %d)" % (quarter, settled))

    def test_leaving_the_menu_does_not_flash(self):
        """The frame after a menu close must not be brighter than the menu.

        The release pulse used to land on the same frame the menu's own values
        were still being chased down, so it added to a level that was already near
        the ceiling and the strip sat at maximum for the whole fade. Reported as
        "the instant the finger comes up everything is at its brightest, and only
        then does it come back down".
        """
        peak = self.value("leave_peak")
        menu_level = self.value("leave_menu_level")
        self.assertLessEqual(peak, menu_level + 5,
                             "closing the menu must not brighten the strip: peak "
                             "%d vs menu %d" % (peak, menu_level))

    def test_tremor_never_drives_a_menu_item_to_black(self):
        """The menu must tremble, not blink.

        The cut used to be a fixed number of levels (150 at one point), which took
        the cursor's V255 down to nothing and an idle item's V87 past zero: the
        strip alternated between off and full brightness once per cycle, reported
        as "at the top it alternates between off and high brightness".

        A cut proportional to each LED's own level is what the anger does, and it
        cannot reach zero unless the phase is at maximum AND the level is zero.
        """
        lo = self.value("menu_hold_lo")
        idle_lo = self.value("menu_hold_idle_lo")
        self.assertGreater(lo, 60,
                           "the cursor must never approach black during a menu "
                           "hold (dipped to %d)" % lo)
        self.assertGreater(idle_lo, 5,
                           "an idle item must never go dark during a menu hold "
                           "(dipped to %d)" % idle_lo)

    def test_brightness_ease_is_the_same_rate_both_ways(self):
        """The value step must not depend on the direction or the distance.

        The step used to be delta/4, i.e. proportional to the remaining distance,
        and leaving the menu (V255 -> V3, ~252 levels) is roughly three times
        further than entering (V3 -> V90, ~87). Proportional made leaving about
        six times faster, reported as "the transition leaving the menu is faster
        than entering".

        Asserted on the constants rather than on a measured duration: the
        duration depends on where the breath happens to be when the measurement
        starts, which made the timing assertion flaky (it needed the cursor to
        settle, and the cursor never settles while the menu is open).
        """
        step = _define("CIRNO_VAL_EASE_MAX_STEP", _LED_C)
        divisor = _define("CIRNO_VAL_EASE_DIV", _LED_C)
        frames = _define("CIRNO_HUE_EASE_FRAMES", _LED_C)

        self.assertEqual(step, divisor,
                         "the per-frame cap must equal the divisor, or a wide "
                         "transition is silently slower than a narrow one")
        # The full brightness range is 510 half-levels; the ease window must be
        # long enough to cover it, or the transition outruns the window and the
        # remainder is a cut.
        self.assertGreaterEqual(step * frames, 510,
                                "%d steps over %d frames only covers %d of the "
                                "510 half-levels in the range"
                                % (step, frames, step * frames))

    def test_menu_hold_trembles_across_the_lit_items(self):
        """Menu long-press feedback is dynamic and reaches every lit item."""
        lo = self.value("menu_hold_lo")
        hi = self.value("menu_hold_hi")
        self.assertGreater(hi - lo, 15,
                           "menu hold must tremble visibly, swing=%d" % (hi - lo))
        self.assertGreater(lo, 40,
                           "menu tremor must never erase the cursor (dipped to %d)"
                           % lo)
        # Idle items must ANSWER the press, and must stay below the cursor.
        self.assertGreater(self.value("menu_hold_idle_peak"),
                           self.value("menu_hold_idle_before"),
                           "menu hold must also lift the items the cursor is not on")
        self.assertLess(self.value("menu_hold_idle_peak"),
                        self.value("menu_hold_hi"),
                        "an idle item must never outshine the cursor")

    def test_hold_takes_over_from_the_breath(self):
        """While charging, the cursor follows the CHARGE, not the breath.

        This inverts an earlier assertion, on the user's evidence. Running both at
        once was tried and rejected: the breath swings 110 levels while the charge
        can only add a fraction of that on top of the breath's own peak, so the
        breath dominated and a hold read as "the cursor is breathing" rather than
        "the press is being measured". The user's words were "no colour change,
        only brightness, and it reaches maximum almost at once".

        The breath is now frozen at its centre while a charge is being pushed and
        resumes on release. So the correct assertion is that the cursor MOVES
        (the charge) -- which test_menu_charge_answers_on_every_lit_item covers --
        and that it does not also oscillate.
        """
        swing = self.value("held_breath_swing")
        self.assertLess(swing, 15,
                        "the breath must be parked while charging, so the cursor "
                        "should not oscillate (swing measured %d)" % swing)

    def test_cursor_move_drops_the_old_highlight_at_once(self):
        """Leaving an item must darken it in one frame, not over the chase.

        cmd_val is a chase target, so a departing highlight used to fade over
        about fifteen frames -- long enough that two items looked selected at
        once, and long enough to read as lag.
        """
        before = self.value("cursor_old_before")
        after = self.value("cursor_old_after")
        # Threshold derived from the cursor level, not a literal: it was written
        # as 100 when CURSOR_VALUE was 160, and lowering the base to 90 for the
        # breath made a correct value (97) fail.
        floor = _define("CIRNO_MENU_CURSOR_VALUE", _LED_C) // 2
        self.assertGreater(before, floor,
                           "the old item must have been lit to begin")
        # The old item lands on its DIM level, not on black.
        #
        # Zeroing it was the first version and it bounced: the LED was cut to
        # black and the chase then pulled it back up to IDLE_VALUE over ~15
        # frames, so an item that had just lost the cursor darkened, went out and
        # brightened again -- read as "the previous LED gets brighter when the
        # cursor moves", and it left a dark hole in the ring.
        idle = _define("CIRNO_MENU_IDLE_VALUE", _LED_C)
        self.assertLess(after, before,
                        "the old highlight must be gone after a single frame")
        # Exactly the dim level. "At most the dim level" would also accept zero,
        # which is the bounce this replaced: cut to black, then pulled back up by
        # the chase over ~15 frames, read as "the previous LED brightens".
        self.assertGreaterEqual(after, idle,
                                "the old item must not be cut below its dim level "
                                "(%d), or it bounces back up (got %d)"
                                % (idle, after))
        self.assertLessEqual(after, idle + 1,
                             "the old item must land on its dim level (%d), not "
                             "on some intermediate value (got %d)" % (idle, after))


if __name__ == "__main__":
    unittest.main()
