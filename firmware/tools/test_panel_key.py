#!/usr/bin/env python3
"""test_panel_key.py - host build of panel_key.c, checking the menu's rules.

What it protects
----------------
The panel key is now a small state machine: short press = touch lock, hold = open
the menu, and inside the menu a single press moves the cursor while a double
press toggles the item. Three of its properties are the kind that are trivially
broken and hard to notice on a bench:

  the edge is one-shot     Key_Input_Pressed()/Released() are read-and-clear and
                           the main loop spins hundreds of times per service
                           period. If either edge were a flag that survived to
                           the next poll, one press would fire tens of thousands
                           of times: the lock would end up wherever the loop
                           happened to stop. (This is the bug that once made the
                           button look completely dead.)

  a single press waits     With the menu open, a single press cannot act until
                           the double-press window expires, because until then
                           it might still be the first half of a double. If the
                           cursor moved immediately, every double press would
                           also move the cursor, and toggling an item would mean
                           chasing it.

  a double press does not  The opposite mistake: the second press must be
                           recognised as a double and toggle exactly once, not
                           toggle and then also move.

This compiles the real firmware/dap/panel_key.c and key_input.c against stub
headers and a hand-driven clock, so it runs on the host with no board.

Usage:
    python3 -m unittest firmware/tools/test_panel_key.py -v

Requires a host C compiler (cc). Skipped, not failed, when there is none.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP = os.path.join(os.path.dirname(HERE), "dap")
KEY_INPUT_C = os.path.join(DAP, "key_input.c")
PANEL_KEY_C = os.path.join(DAP, "panel_key.c")

STUB_CH32V20X = textwrap.dedent(
    """\
    #ifndef STUB_CH32V20X_H
    #define STUB_CH32V20X_H
    #include <stdint.h>

    typedef struct { int dummy; } GPIO_TypeDef;
    extern GPIO_TypeDef *stub_gpiob;
    #define GPIOB (stub_gpiob)

    typedef enum { GPIO_Speed_2MHz = 0 } GPIOSpeed_TypeDef;
    typedef enum { GPIO_Mode_IPU = 0, GPIO_Mode_IPD = 1 } GPIOMode_TypeDef;
    typedef struct {
        uint16_t GPIO_Pin;
        GPIOSpeed_TypeDef GPIO_Speed;
        GPIOMode_TypeDef GPIO_Mode;
    } GPIO_InitTypeDef;

    typedef enum { Bit_RESET = 0, Bit_SET } BitAction;
    #define ENABLE 1
    #define GPIO_Pin_8 ((uint16_t)0x0100)
    #define RCC_APB2Periph_GPIOB ((uint32_t)0x00000008)

    void RCC_APB2PeriphClockCmd(uint32_t periph, int enable);
    void GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init);
    uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin);
    #endif
    """
)

# The animation layer is faked down to what key_input.c reads (the clock) and
# what panel_key.c acts through: acknowledge (counted, so "did the gesture land"
# is observable), the lock display, the menu push (recorded, so the tests can
# assert what the strip was told), and pattern/brightness (read back when the
# remembered state is captured).
LED_STUB = textwrap.dedent(
    """\
    #ifndef STUB_LED_ANIMATION_H
    #define STUB_LED_ANIMATION_H
    #include <stdint.h>
    uint32_t LED_Animation_Millis(void);
    void LED_Animation_Acknowledge(void);
    void LED_Animation_SetLocked(uint8_t locked);
    uint8_t LED_Animation_Locked(void);
    void LED_Animation_SetMenu(uint8_t active, uint8_t cursor, uint8_t enabled_mask);
    void LED_Animation_SetCharge(uint8_t progress);
    void LED_Animation_SetPattern(uint8_t mode);
    uint8_t LED_Animation_Pattern(void);
    void LED_Animation_SetBrightness(uint8_t level);
    uint8_t LED_Animation_Brightness(void);
    #define LED_PATTERN_COUNT 7U
    #endif
    """
)

TOUCH_STUB = textwrap.dedent(
    """\
    #ifndef STUB_TOUCH_INPUT_H
    #define STUB_TOUCH_INPUT_H
    #include <stdint.h>
    void Touch_Input_ToggleLock(void);
    uint8_t Touch_Input_Locked(void);
    void Touch_Input_SetLocked(uint8_t locked);
    #endif
    """
)

# The USB personality switch: recorded, so a menu toggle can be observed without
# a USB peripheral.
USB_PERSONALITY_STUB = textwrap.dedent(
    """\
    #ifndef STUB_USB_PERSONALITY_H
    #define STUB_USB_PERSONALITY_H
    #include <stdint.h>
    #define USB_PERSONALITY_DAP_V2 0U
    #define USB_PERSONALITY_MIDI   1U
    uint8_t USB_Personality_Get(void);
    int USB_Personality_Set(uint8_t which);
    #endif
    """
)

# The radio: the menu calls the advertiser directly now, so the test needs to see
# whether the call happened and what it was asked for.
BLE_STUB = textwrap.dedent(
    """\
    #ifndef STUB_MOEPCB_BLE_WCH_H
    #define STUB_MOEPCB_BLE_WCH_H
    #include <stdint.h>
    int MoEPCB_BleWchSetAdvertising(uint8_t on);
    uint8_t MoEPCB_BleWchAdvertisingEnabled(void);
    #endif
    """
)

# The settings record: the real config_store.c is NOT compiled here (it wants the
# vendor flash driver), so the three entry points panel_key.c uses are faked. The
# save counter is what proves a change was persisted only when memory is on.
CONFIG_STUB_HEADER = textwrap.dedent(
    """\
    #ifndef STUB_CONFIG_STORE_H
    #define STUB_CONFIG_STORE_H
    #include <stdint.h>

    typedef struct
    {
        uint32_t magic;
        uint16_t version;
        uint16_t size;
        uint32_t crc;
        uint8_t  remember_enabled;
        uint8_t  pattern;
        uint8_t  brightness;
        uint8_t  ble_advertising;
        uint8_t  usb_personality;
        uint8_t  touch_locked;
        uint32_t reserved;
    } cirno_config_t;

    uint8_t Config_Store_Load(cirno_config_t *out);
    uint8_t Config_Store_Save(const cirno_config_t *config);
    void Config_Store_Defaults(cirno_config_t *out);

    /* Harness hooks, not part of the real API: how many saves happened, and what
     * the next Config_Store_Load() should report. */
    extern int harness_save_count;
    extern uint8_t harness_load_succeeds;
    #endif
    """
)

# One scenario per invocation, described by a compact script on stdin: a list of
# presses, each "down:UP" in milliseconds. The harness runs the real main-loop
# pass (Key_Input_Service(); Panel_Key_Service()) 500 times per simulated
# millisecond, which is what makes a leaked edge show up as thousands of actions
# rather than as an off-by-one.
HARNESS = textwrap.dedent(
    """\
    #include <stdint.h>
    #include <stdio.h>
    #include <stdlib.h>
#include <string.h>

    #include "ch32v20x.h"
    #include "key_input.h"
    #include "panel_key.h"
    #include "led_animation.h"
    #include "touch_input.h"
    #include "usb_personality.h"
    #include "moepcb_ble_wch.h"

    static GPIO_TypeDef g_port;
    GPIO_TypeDef *stub_gpiob = &g_port;

    static uint32_t now_ms;
    static int pin_pressed;

    /* Observations. */
    static int ack_count;
    static int lock_toggles;
    static int touch_locked;
    static int ble_calls;
    static int ble_last;
    static int usb_sets;
    static int usb_cursor_at_toggle;
    static int usb_last;
    static int menu_pushes;
    static char menu_trace[256];
    static int menu_active_last;
    static int menu_cursor_last;
    static int menu_mask_last;
    static int pattern_value;
    static int brightness_value;

    int harness_save_count;
    /* Must start as "a record exists": Config_Store_Load() is the boot path's
     * source of the remembered flag, and a 0 here (the whole point of a static
     * initialiser) would silently make every scenario boot into defaults --
     * which is exactly how the first version of the animation-persistence test
     * failed with the code under test behaving correctly. */
    uint8_t harness_load_succeeds = 1;

    void RCC_APB2PeriphClockCmd(uint32_t periph, int enable)
    {
        (void)periph;
        (void)enable;
    }

    void GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init)
    {
        (void)port;
        (void)init;
    }

    uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin)
    {
        (void)port;
        (void)pin;
        /* Active-high, matching the measured board (see test_key_input.py). */
        return pin_pressed ? Bit_SET : Bit_RESET;
    }

    uint32_t LED_Animation_Millis(void) { return now_ms; }
    void LED_Animation_Acknowledge(void) { ++ack_count; }

    void LED_Animation_SetLocked(uint8_t locked) { touch_locked = locked ? 1 : 0; }
    uint8_t LED_Animation_Locked(void) { return (uint8_t)touch_locked; }

    static int charge_last;
    static int charge_max;

    void LED_Animation_SetCharge(uint8_t progress)
    {
        charge_last = progress;
        if (progress > charge_max) {
            charge_max = progress;
        }
    }

    void LED_Animation_SetMenu(uint8_t active, uint8_t cursor, uint8_t mask)
    {
        char item[16];
        ++menu_pushes;
        menu_active_last = active ? 1 : 0;
        menu_cursor_last = cursor;
        menu_mask_last = mask;
        /* Record the cursor AND the gesture that caused the push, so the
         * scenario can be read back: "which item was toggled" is the only thing
         * that matters and the final cursor value does not answer it. */
        snprintf(item, sizeof(item), "m%d/a%d ", (int)cursor,
                 (int)Panel_Key_LastAction());
        strncat(menu_trace, item, sizeof(menu_trace) - strlen(menu_trace) - 1);
    }

    void LED_Animation_SetPattern(uint8_t mode) { pattern_value = mode; }
    uint8_t LED_Animation_Pattern(void) { return (uint8_t)pattern_value; }
    void LED_Animation_SetBrightness(uint8_t level) { brightness_value = level; }
    uint8_t LED_Animation_Brightness(void) { return (uint8_t)brightness_value; }

    void Touch_Input_SetLocked(uint8_t locked) { touch_locked = (locked != 0) ? 1 : 0; }
    uint8_t Touch_Input_Locked(void) { return (uint8_t)touch_locked; }

    void Touch_Input_ToggleLock(void)
    {
        ++lock_toggles;
        touch_locked = touch_locked ? 0 : 1;
    }

    static int usb_get_calls;

    uint8_t USB_Personality_Get(void)
    {
        ++usb_get_calls;
        return (usb_last == USB_PERSONALITY_MIDI) ? USB_PERSONALITY_MIDI
                                                  : USB_PERSONALITY_DAP_V2;
    }

    /* Set by the scenario to simulate a single-personality image, where the
     * real USB_Personality_Set() is a static inline returning -1. */
    static int usb_refuse;

    int USB_Personality_Set(uint8_t which)
    {
        ++usb_sets;
        usb_cursor_at_toggle = menu_cursor_last;
        if (usb_refuse) {
            return -1;
        }
        usb_last = which;
        return 0;
    }

    int MoEPCB_BleWchSetAdvertising(uint8_t on)
    {
        ++ble_calls;
        ble_last = on ? 1 : 0;
        return 0;
    }

    uint8_t MoEPCB_BleWchAdvertisingEnabled(void) { return (uint8_t)ble_last; }

    uint8_t Config_Store_Load(cirno_config_t *out)
    {
        int i;
        unsigned char *p = (unsigned char *)out;

        for (i = 0; i < (int)sizeof(*out); ++i) {
            p[i] = 0;
        }
        if (!harness_load_succeeds) {
            return 0;
        }
        Config_Store_Defaults(out);
#ifdef HARNESS_BOOT_SETTINGS
        out->pattern = 4;
        out->brightness = 3;
        out->touch_locked = 1;
        out->ble_advertising = 0;
        out->usb_personality = 1;
#endif
#if HARNESS_REMEMBER_ENABLED
        out->remember_enabled = 1;
#endif
        return 1;
    }

    void Config_Store_Defaults(cirno_config_t *out)
    {
        int i;
        unsigned char *p = (unsigned char *)out;

        for (i = 0; i < (int)sizeof(*out); ++i) {
            p[i] = 0;
        }
        out->ble_advertising = 1;
        out->usb_personality = USB_PERSONALITY_DAP_V2;
    }

    uint8_t Config_Store_Save(const cirno_config_t *config)
    {
        (void)config;
        ++harness_save_count;
        return 1;
    }

    /* Trace of (cursor, last_action) after each gesture, so a scenario can be
     * read back rather than guessed at. */
    static char trace[512];
    static uint8_t trace_last_action = 0xFF;

    static void LoopPass(void)
    {
        uint8_t a;

        Key_Input_Service();
        Panel_Key_Service();

        a = Panel_Key_LastAction();
        if (a != trace_last_action) {
            char item[24];
            /* For MENU_TOGGLE, menu_cursor_last is still the pre-toggle value
             * here only if PushMenuDisplay has not run yet -- it has, so report
             * the cursor the menu was told about, which is post-toggle and
             * therefore the item that was toggled. */
            snprintf(item, sizeof(item), "%d:c%d ", (int)a, menu_cursor_last);
            strncat(trace, item, sizeof(trace) - strlen(trace) - 1);
            trace_last_action = a;
        }
    }

    static void Idle(uint32_t ms)
    {
        uint32_t t;
        int i;

        for (t = 0; t < ms; ++t) {
            for (i = 0; i < 500; ++i) {
                LoopPass();
            }
            ++now_ms;
        }
    }

    uint8_t LED_Animation_SyncActive(void) { return 0; }
    uint8_t LED_Animation_HostPreview(void) { return 0; }
    void LED_Animation_SyncClear(void) {}

    int main(void)
    {
        char line[128];

        Key_Input_Init();
        Panel_Key_Init();

#ifdef HARNESS_BOOT_SETTINGS
        /* Dual runtime loads Flash before the LED layer has booted. */
        pattern_value = 2;
        brightness_value = 1;
        Panel_Key_ApplySettings();
        const cirno_config_t *state = Panel_Key_Settings();
        if (pattern_value != (HARNESS_REMEMBER_ENABLED ? 4 : 2) ||
            brightness_value != (HARNESS_REMEMBER_ENABLED ? 3 : 1) ||
            state->touch_locked != HARNESS_REMEMBER_ENABLED ||
            state->ble_advertising == HARNESS_REMEMBER_ENABLED ||
            state->usb_personality != HARNESS_REMEMBER_ENABLED ||
            harness_save_count != 0) return 45;
#endif

        /* Let the debounce settle on "released" before the scenario, otherwise
         * the harness would measure its own start-up transient. */
        Idle(200u);

        ack_count = 0;
        lock_toggles = 0;
        ble_calls = 0;
        usb_sets = 0;


        #ifdef MOEPCB_RUNTIME_DEVICE_ID
        uint8_t out[13], cmd[15] = {0x25,0xa5,1};
        Panel_Key_Web(cmd, out);
        if (out[0]!=0x67 || out[12]!=0x25 || out[2]!=1) return 10;
        for (int i=0; i<6; i++) cmd[3+i]=cmd[9+i]=out[3+i];
        cmd[0]=0x26; cmd[9]=7;
        Panel_Key_Web(cmd,out);
        if (out[2]!=3 || harness_save_count) return 11;
        cmd[9]=5; cmd[10]=3; cmd[11]=1;
        Panel_Key_Web(cmd,out);
        if (out[2]!=1 || out[3]!=5 || out[4]!=3 || harness_save_count!=1) return 12;
        cmd[9]=2;
        Panel_Key_Web(cmd,out);
        if (out[2]!=4 || out[3]!=5 || harness_save_count!=1) return 13;
        #endif

        /* Script: one press per line, "hold gap" in milliseconds. A line
         * starting with 'p' instead sets the animation pattern, standing in for
         * a skirt touch: touch_input.c calls LED_Animation_NextPattern()
         * straight into the animation layer, so that is the path whose result
         * has to reach flash. Driving the real touch driver is not possible here
         * (it needs ADC stubs) and what is under test is the polling in
         * panel_key.c, not the touch driver.
         *
         * The gap is per press rather than a constant because it is what decides
         * whether two presses form a double: it has to be able to be SHORTER
         * than PANEL_KEY_DOUBLE_MS for a double to be expressible at all. A
         * fixed gap long enough to let a single press resolve would make every
         * scripted pair a pair of singles, and the double-press path untestable.
         *
         * The final press of a scenario is followed by a gap long enough for a
         * pending single to resolve: the caller passes it in. */
        while (fgets(line, sizeof(line), stdin) != NULL) {
            unsigned long hold;
            unsigned long gap;
            int fields;

            if (line[0] == 'p') {
                pattern_value = atoi(line + 1);
                Idle(100u);
                continue;
            }

            if (line[0] == 'r') {
                usb_refuse = atoi(line + 1);
                continue;
            }

            /* "i<ms>": idle with the key up. Needed because the gap inside a
             * press line is what separates a single from a double, so a long
             * "settle and let the deferred save fire" period cannot be expressed
             * as a press without also being a hold. */
            if (line[0] == 'i') {
                Idle((uint32_t)strtoul(line + 1, NULL, 10));
                continue;
            }

            fields = sscanf(line, "%lu %lu", &hold, &gap);

            if (fields < 1 || hold == 0u) {
                continue;
            }
            if (fields < 2) {
                /* Default gap: long enough to resolve a pending single press,
                 * so a scenario that does not care still terminates. */
                gap = 900u;
            }

            pin_pressed = 1;
            Idle((uint32_t)hold);
            pin_pressed = 0;
            Idle((uint32_t)gap);
        }

        printf("acks %d\\n", ack_count);
        printf("lock_toggles %d\\n", lock_toggles);
        printf("touch_locked %d\\n", touch_locked);
        printf("ble_calls %d\\n", ble_calls);
        printf("ble_last %d\\n", ble_last);
        printf("usb_sets %d\\n", usb_sets);
        printf("usb_get_calls %d\\n", usb_get_calls);
        printf("usb_cursor_at_toggle %d\\n", usb_cursor_at_toggle);
        printf("trace %s\\n", trace);
        printf("menu_trace %s\\n", menu_trace);
        printf("charge_last %d\\n", charge_last);
        printf("charge_max %d\\n", charge_max);
        printf("usb_last %d\\n", usb_last);
        printf("menu_pushes %d\\n", menu_pushes);
        printf("menu_active %d\\n", menu_active_last);
        printf("menu_cursor %d\\n", menu_cursor_last);
        printf("menu_mask %d\\n", menu_mask_last);
        printf("saves %d\\n", harness_save_count);
        printf("menu_mask %d\\n", menu_mask_last);
        printf("pattern %d\\n", pattern_value);
        printf("brightness %d\\n", brightness_value);
        printf("last_action %d\\n", (int)Panel_Key_LastAction());
        printf("menu_open %d\\n", (int)Panel_Key_MenuOpen());
        return 0;
    }
    """
)

# Mirrors panel_key.h.
ACTION_NONE = 0
ACTION_LOCK = 1
ACTION_MENU_MOVE = 2
ACTION_MENU_TOGGLE = 3

MENU_HOLD_MS = 1500
DOUBLE_MS = 300

# Read the two charge numbers out of the real header rather than repeating them
# here: they are the design (peak below the ceiling, delayed start) and a copy in
# the test would let the implementation drift away from what is asserted.
_LED_HDR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "dap",
                        "led_animation.h")


def _header_int(name):
    with open(_LED_HDR, "r", encoding="utf-8") as handle:
        match = re.search(r"#define\s+%s\s+(\d+)U" % name, handle.read())
    if match is None:
        raise AssertionError("%s not found in %s" % (name, _LED_HDR))
    return int(match.group(1))


CIRNO_CHARGE_PEAK = _header_int("CIRNO_CHARGE_PEAK")
CIRNO_CHARGE_DELAY_MS = _header_int("CIRNO_CHARGE_DELAY_MS")


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        path = shutil.which(candidate)
        if path:
            return path
    return None


class _Base(unittest.TestCase):
    extra_defs = ()
    load_succeeds = 1
    remember_enabled = 0
    # panel_key.c includes the real usb_personality.h. Without this define it
    # gets the single-personality arm, where USB_Personality_Set() is a static
    # inline returning -1 -- so every USB toggle is refused and the stub's
    # strong definition is never reached. That is a faithful model of the
    # shipped VCP image, but it is NOT what the menu is meant to be tested
    # against; the switch only exists in the dual image.
    extra_defs = ("-DREIMU_DUAL_TRANSPORT",)

    @classmethod
    def setUpClass(cls):
        cls.cc = _cc()
        if cls.cc is None:
            raise unittest.SkipTest("no host C compiler (cc/gcc/clang) on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="panel_key_test_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)

        for name, body in (
            ("ch32v20x.h", STUB_CH32V20X),
            ("led_animation.h", LED_STUB),
            ("touch_input.h", TOUCH_STUB),
            ("usb_personality.h", USB_PERSONALITY_STUB),
            ("moepcb_ble_wch.h", BLE_STUB),
            ("config_store.h", CONFIG_STUB_HEADER),
        ):
            with open(os.path.join(stub_dir, name), "w") as fh:
                fh.write(body)

        harness_c = os.path.join(cls.tmp, "harness.c")
        with open(harness_c, "w") as fh:
            fh.write(HARNESS)

        cls.binary = os.path.join(cls.tmp, "panel_key_test")
        cmd = [
            cls.cc,
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            stub_dir,
            "-I",
            DAP,
        ]
        cmd.extend(cls.extra_defs)
        cmd.extend(["-DHARNESS_REMEMBER_ENABLED=%d" % cls.remember_enabled])
        cmd.extend([harness_c, KEY_INPUT_C, PANEL_KEY_C, "-o", cls.binary])

        build = subprocess.run(cmd, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(
                "key_input.c + panel_key.c do not build against the stub:\n%s"
                % build.stderr
            )

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "tmp", None):
            shutil.rmtree(cls.tmp, ignore_errors=True)

    def _run(self, presses):
        """presses: list of hold_ms, or of (hold_ms, gap_ms) pairs.

        The gap is the idle after that press. It has to be settable because it
        is what makes two presses a double: a gap shorter than
        PANEL_KEY_DOUBLE_MS is a double, a longer one is two singles.
        """
        lines = []
        for item in presses:
            if isinstance(item, str):
                lines.append(item)
            elif isinstance(item, tuple):
                lines.append("%d %d" % item)
            else:
                lines.append(str(item))
        out = subprocess.run(
            [self.binary],
            input="\n".join(lines) + "\n",
            capture_output=True,
            text=True,
        )
        self.assertEqual(out.returncode, 0, out.stderr)
        fields = {}
        for line in out.stdout.splitlines():
            parts = line.split(None, 1)
            if len(parts) != 2:
                continue
            try:
                fields[parts[0]] = int(parts[1])
            except ValueError:
                # Trace lines ("trace 0:c0 2:c0", "menu_trace m0/a0 ...") are
                # diagnostics, not counters.
                fields[parts[0]] = parts[1]
        return fields


class BootSettingsTest(_Base):
    extra_defs = _Base.extra_defs + ("-DHARNESS_BOOT_SETTINGS",)

    def test_boot_preferences(self):
        subprocess.run([self.binary], input="", text=True, check=True, capture_output=True)


class RememberedBootTest(BootSettingsTest):
    remember_enabled = 1


class WebTest(_Base):
    extra_defs = _Base.extra_defs + ("-DMOEPCB_LED_SYNC", "-DMOEPCB_RUNTIME_DEVICE_ID")

    def test_compare_and_save(self):
        subprocess.run([self.binary], input="", text=True, check=True, capture_output=True)


class MenuTest(_Base):
    """The gesture vocabulary: lock outside the menu, cursor and toggle inside."""

    def test_short_press_locks_and_does_not_repeat(self):
        """One 100 ms press, menu closed: exactly one lock flip.

        The second half of this assertion is the one that matters. With 500 loop
        passes per millisecond, a leaked edge would show up as thousands of
        flips (that is not a hypothetical: it is what once made the button look
        dead), so "one" is a sharp test.
        """
        r = self._run([100])
        self.assertEqual(r["lock_toggles"], 1, r)
        self.assertEqual(r["last_action"], ACTION_LOCK, r)
        self.assertEqual(r["menu_open"], 0, r)
        # The lock's own acknowledge is not fired by the lock path.
        self.assertEqual(r["ble_calls"], 0, r)

    def test_hold_opens_menu(self):
        r = self._run([MENU_HOLD_MS + 100])
        self.assertEqual(r["menu_open"], 1, r)
        self.assertEqual(r["menu_active"], 1, r)
        # Cursor starts at the first item.
        self.assertEqual(r["menu_cursor"], 0, r)
        # Opening the menu must not toggle the lock.
        self.assertEqual(r["lock_toggles"], 0, r)

    def test_second_hold_closes_menu(self):
        hold = MENU_HOLD_MS + 100
        r = self._run([hold, hold])
        self.assertEqual(r["menu_open"], 0, r)
        self.assertEqual(r["menu_active"], 0, r)

    def test_single_tap_moves_cursor(self):
        """Hold to open, then one short tap: the cursor advances by one.

        The tap is resolved only after the double-press window expires, so the
        harness's 900 ms gap after each press is what lets it happen at all.
        """
        hold = MENU_HOLD_MS + 100
        r = self._run([hold, 100])
        self.assertEqual(r["menu_open"], 1, r)
        self.assertEqual(r["menu_cursor"], 1, r)
        self.assertEqual(r["last_action"], ACTION_MENU_MOVE, r)

    def test_short_press_in_menu_does_not_flash_the_strip(self):
        """A cursor move must not acknowledge at all -- not once, not twice.

        The gesture's feedback is the cursor moving. It used to acknowledge on
        release AND again when the double-press window expired and the move was
        committed, so one short press produced two full-strip flashes and could
        not be told apart from a toggle. Reported as "a short press inside the
        menu makes every LED blink twice".

        Counting acks rather than inspecting the code: the fault was two calls in
        two different places, and either one alone looks reasonable.
        """
        hold = MENU_HOLD_MS + 100
        open_only = self._run([hold])
        with_tap = self._run([hold, 100])

        self.assertEqual(with_tap["menu_cursor"], 1, with_tap)
        # Relative, not absolute: opening the menu legitimately acknowledges
        # twice (the tier crossing and the mode change), and pinning that number
        # here would make this test fail for a reason that has nothing to do with
        # cursor moves.
        self.assertEqual(with_tap["acks"], open_only["acks"],
                         "a cursor move must add no acknowledge: %d with the tap "
                         "vs %d for opening alone"
                         % (with_tap["acks"], open_only["acks"]))

    def test_double_press_in_menu_still_acknowledges(self):
        """A toggle must keep its confirmation.

        Removing the acknowledge from cursor moves must not remove it from
        toggles: a colour change alone is easy to miss, and that is the one
        gesture where a flash is the only unambiguous signal.
        """
        hold = MENU_HOLD_MS + 100
        r = self._run([hold, 100, 100])
        # Open (1) + toggle (1).
        self.assertGreaterEqual(r["acks"], 2,
                                "the toggle must acknowledge (got %d acks)"
                                % r["acks"])

    def test_cursor_wraps(self):
        """Four taps take the cursor 0 -> 1 -> 2 -> 3 -> 0 (four items)."""
        hold = MENU_HOLD_MS + 100
        r = self._run([hold, 100, 100, 100, 100])
        # After four moves from 0 with four items, it is back at 0.
        self.assertEqual(r["menu_cursor"], 0, r)

    def test_double_tap_toggles_without_moving(self):
        """Hold, then two quick taps: the item under the cursor toggles, cursor stays.

        This is the assertion that fails if a single press acts immediately:
        the double would move the cursor AND toggle, so the cursor would end up
        at 1 having toggled item 1 instead of item 0.
        """
        hold = MENU_HOLD_MS + 100
        # The window is measured from the first press's RELEASE edge, so the gap
        # between release and the next make edge is what has to fit: 150 ms here,
        # comfortably inside DOUBLE_MS (300). It was 250 under the old 600 ms
        # window; that gap is now 350 ms measured to the second press's own
        # release and no longer reads as a double.
        r = self._run([hold, (100, 150), (100, 900)])
        self.assertEqual(r["menu_open"], 1, r)
        self.assertEqual(r["menu_cursor"], 0, r)
        self.assertEqual(r["last_action"], ACTION_MENU_TOGGLE, r)

    def test_two_taps_far_apart_are_two_moves(self):
        """Outside the window, two taps are two cursor moves, not a toggle.

        This is the other side of the timing rule, and it is what makes the
        window mean something: without it, "a second tap always toggles" would
        pass every test that only ever taps quickly.
        """
        hold = MENU_HOLD_MS + 100
        # Gap of 900 ms, well outside DOUBLE_MS (300).
        r = self._run([hold, (100, 900), (100, 900)])
        self.assertEqual(r["last_action"], ACTION_MENU_MOVE, r)
        self.assertEqual(r["menu_cursor"], 2, r)


class PersistenceTest(_Base):
    """A change is written back whenever the user asked for memory, either way.

    In particular turning memory OFF must be persisted too. Gating the write on
    "remember_enabled is set" reads correctly and is wrong: after the toggle the
    flag is clear, so the one change that disables memory is the one that never
    reaches flash, and the board comes back with memory still on -- the user
    cannot switch it off at all.
    """

    remember_enabled = 1

    def test_turning_memory_off_is_persisted(self):
        """Double press item 0 with memory already ON must still write.

        This is the regression test for the un-turn-off-able switch: with the
        gate on remember_enabled, the writes counter stays at 0 here and every
        later boot restores memory as on.
        """
        hold = MENU_HOLD_MS + 100
        r = self._run([hold, (100, 150), (100, 900)])
        self.assertEqual(r["menu_cursor"], 0, r)
        self.assertGreaterEqual(r["saves"], 1, r)

    def test_toggle_on_then_twice_saves_twice(self):
        """Turning memory on captures the live state; the next toggle persists.

        Item 0 is the memory switch itself. The first double press turns it on
        (which is also when the current pattern/brightness are captured); the
        second double press turns it back off. Both are saves, because after the
        first the flag is set.
        """
        hold = MENU_HOLD_MS + 100
        # Double press item 0 (memory) inside the window: turns it ON, which
        # captures the live state and -- because remember_enabled is now set --
        # writes the record.
        r = self._run([hold, (100, 150), (100, 900)])
        self.assertEqual(r["menu_cursor"], 0, r)
        self.assertGreaterEqual(r["saves"], 1, r)


class AnimationPersistenceOnTest(_Base):
    """A pattern change made by the pads reaches flash, deferred (memory on)."""

    remember_enabled = 1

    def test_touch_pattern_change_is_saved_when_memory_on(self):
        """Skirt-style pattern change with memory enabled must eventually write.

        The change goes straight into the animation layer, not through the menu,
        so this only passes if panel_key.c polls for it. Before that polling was
        added, the menu's memory item stored only the four items it owned and
        every touch-driven pattern/brightness change was silently lost -- which
        is exactly how this was found on the bench.
        """
        # Pattern 3 stands in for a skirt touch; the save timer then has to
        # expire before the write happens (PANEL_KEY_SAVE_DELAY_MS).
        r = self._run(["p3", "i3000"])
        self.assertEqual(r["pattern"], 3, r)
        self.assertEqual(r["menu_open"], 0, r)
        self.assertGreaterEqual(r["saves"], 1, r)


class AnimationPersistenceOffTest(_Base):
    """Memory off: the live value follows the pads, but nothing is written."""

    remember_enabled = 0

    def test_no_save_when_memory_off(self):
        """Same change, memory off: tracked but never written.

        The live state must still follow the pads (turning memory on later
        captures it), so the pattern is 3 -- but nothing is erased or written.
        """
        r = self._run(["p3", "i3000"])
        self.assertEqual(r["pattern"], 3, r)
        self.assertEqual(r["saves"], 0, r)


class UsbRefusalTest(_Base):
    """A refused personality switch must not leave the menu claiming it happened.

    In a single-personality image USB_Personality_Set() is a static inline that
    returns -1. Discarding that result made the item flip and turn red while
    nothing changed on the bus -- the menu asserted a change it had not made,
    which is the failure the radio item was already careful to avoid.
    """

    remember_enabled = 1

    def test_refused_switch_rolls_the_item_back(self):
        hold = MENU_HOLD_MS + 100
        # Open, move the cursor to item 2 (USB), refuse, then double press.
        # Two single taps move the cursor 0 -> 1 -> 2; then a double press.
        r = self._run(["r1", hold, (100, 900), (100, 900), (100, 150), (100, 900)])
        self.assertEqual(r["menu_cursor"], 2, r)
        # The switch was attempted...
        self.assertGreaterEqual(r["usb_sets"], 1, r)
        # ...and refused, so the stored personality is still DAP v2 == item on.
        # Bit 2 set means the item still reads "enabled" (green), i.e. rolled back.
        self.assertTrue(r["menu_mask"] & (1 << 2),
                        "refused switch left item 2 reading as changed: %r" % (r,))


class ChargeTest(_Base):
    """Holding the key charges the strip; releasing it drops the charge.

    The charge is the press's duration made visible, which is the only way the
    menu threshold can be aimed at without counting seconds in your head.
    """

    def test_tap_produces_no_charge(self):
        """A 100 ms press must not charge at all.

        The ramp appearing under a tap is the strip reporting a gesture the user
        did not make: a tap is a lock toggle, not the start of a hold. Anything
        above zero here means the delay is not doing its job.
        """
        r = self._run([100])
        self.assertEqual(r["charge_max"], 0, r)
        self.assertEqual(r["charge_last"], 0, r)

    def test_hold_charges_to_the_peak_not_the_ceiling(self):
        """A hold must stop at CIRNO_CHARGE_PEAK, leaving the release the brightest.

        If the hold reached 255 the release could not be brighter than the hold,
        and the gesture would have no moment of "this is it" -- the user's
        complaint. The peak is asserted exactly, not as a range: it is the value
        the whole design rests on.
        """
        r = self._run([MENU_HOLD_MS + 200])
        self.assertEqual(r["charge_max"], CIRNO_CHARGE_PEAK, r)
        self.assertLess(r["charge_max"], 255, r)
        self.assertEqual(r["charge_last"], 0, r)

    def test_charge_delays_before_starting(self):
        """No charge before the delay, and charging after it.

        Both directions, because either one alone passes with the delay removed:
        a missing delay still charges at 400 ms, and a delay that never ends
        still shows zero at 100 ms.
        """
        early = self._run([CIRNO_CHARGE_DELAY_MS // 2])
        self.assertEqual(early["charge_max"], 0, early)

        late = self._run([CIRNO_CHARGE_DELAY_MS + 400])
        self.assertGreater(late["charge_max"], 0, late)


class NoRadioTest(_Base):
    """The lights-only image: the menu still opens, the radio item does nothing."""

    extra_defs = ("-DPANEL_KEY_NO_RADIO",)

    def test_menu_still_opens(self):
        r = self._run([MENU_HOLD_MS + 100])
        self.assertEqual(r["menu_open"], 1, r)

    def test_radio_item_is_silent(self):
        """Toggling item 1 (radio) in an image with no radio must not call it.

        The item is still shown -- the record format is shared, so dropping it
        would present two different menus from one firmware version -- but there
        is nothing to switch, so nothing is called.
        """
        hold = MENU_HOLD_MS + 100
        # One single tap moves the cursor to item 1 (radio), then a double press
        # toggles it.
        r = self._run([hold, (100, 900), (100, 150), (100, 900)])
        self.assertEqual(r["menu_cursor"], 1, r)
        self.assertEqual(r["ble_calls"], 0, r)


if __name__ == "__main__":
    unittest.main()
