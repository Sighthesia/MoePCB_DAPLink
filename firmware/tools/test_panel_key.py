#!/usr/bin/env python3
"""test_panel_key.py - host build of key_input.c + panel_key.c, checking the tiers.

What it protects
----------------
The PB8 key now has three actions by press duration (short = touch lock,
>=1.5 s = radio, >=3 s = MIDI/DAP). panel_key.c decides that on the RELEASE,
using Key_Input_Released() / Key_Input_HoldMillis() from key_input.c. Two things
have to hold, and both are the kind of thing that compiles and looks right while
being wrong on the board:

1. The tier boundaries. A press of 100 ms must be a lock, 1600 ms the radio,
   3200 ms MIDI -- checked under PANEL_KEY_NO_RADIO too, where the two long
   tiers must collapse to NONE (the lights+touch image has neither radio nor
   USB, so acknowledging a switch it does not have would be a lie).
2. That each gesture fires EXACTLY ONCE. This is the bug the button already had
   once: the main loop spins tens of thousands of times per 20 ms service
   period, so an edge that is not consumed on first read is replayed by every
   iteration in between. The old symptom was 10000 toggles for one press. Here
   it would be 10000 radio toggles -- once a real advertising switch replaces the
   placeholder in step 2, that is not a cosmetic bug.

Why the harness counts actions per loop pass
--------------------------------------------
The harness spins the real main-loop shape (hundreds of passes per
millisecond) and records every (millisecond, action) pair in which
Panel_Key_LastAction() CHANGED. "Changed" rather than "was non-zero" on purpose:
last_action is a record, not an event, so it stays at the last gesture for the
rest of the run. Spawn counting therefore has to happen at the transition, and
the transition count is what fails when the release edge is not a one-shot.

If the implementation regresses in either direction -- a release that fires per
loop pass, or a tier that never fires -- one of the tests below reports the
wrong number of transitions or the wrong action.

Usage:
    python3 -m unittest firmware/tools/test_panel_key.py -v
    python3 firmware/tools/test_panel_key.py -v

Requires a host C compiler (cc). Skipped, not failed, when there is none.
"""

import os
import shutil
import subprocess
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP = os.path.join(os.path.dirname(HERE), "dap")
KEY_INPUT_C = os.path.join(DAP, "key_input.c")
PANEL_KEY_C = os.path.join(DAP, "panel_key.c")

# Same stub ch32v20x.h as test_key_input.py: key_input.c only needs the GPIO
# types and the two calls it makes on the port.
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
# what panel_key.c acts through (acknowledge, lock display). Counting re-arms of
# the acknowledge is what lets the tier-crossing flash be checked without a strip.
LED_STUB = textwrap.dedent(
    """\
    #ifndef STUB_LED_ANIMATION_H
    #define STUB_LED_ANIMATION_H
    #include <stdint.h>
    uint32_t LED_Animation_Millis(void);
    void LED_Animation_Acknowledge(void);
    void LED_Animation_SetLocked(uint8_t locked);
    uint8_t LED_Animation_Locked(void);
    #endif
    """
)

# touch_input.c is faked to just the lock state; panel_key.c must not need any
# other part of the touch driver to perform the lock action.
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

# One scenario per invocation. argv[1] is the hold in milliseconds; argv[2] is
# "none" or "radio", which picks the PANEL_KEY_NO_RADIO build.
HARNESS = textwrap.dedent(
    """\
    #include <stdint.h>
    #include <stdio.h>
    #include <stdlib.h>

    #include "ch32v20x.h"
    #include "key_input.h"
    #include "panel_key.h"
    #include "led_animation.h"
    #include "touch_input.h"

    static GPIO_TypeDef g_port;
    GPIO_TypeDef *stub_gpiob = &g_port;

    static uint32_t now_ms;
    static int pin_pressed;

    /* Observations. */
    static int ack_count;
    static int lock_toggles;
    static int touch_locked;
    static int ble_calls;
    static int midi_calls;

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

    uint32_t LED_Animation_Millis(void)
    {
        return now_ms;
    }

    void LED_Animation_Acknowledge(void)
    {
        ++ack_count;
    }

    void LED_Animation_SetLocked(uint8_t locked)
    {
        touch_locked = locked ? 1 : 0;
    }

    uint8_t LED_Animation_Locked(void)
    {
        return (uint8_t)touch_locked;
    }

    void Touch_Input_SetLocked(uint8_t locked)
    {
        touch_locked = (locked != 0) ? 1 : 0;
    }

    uint8_t Touch_Input_Locked(void)
    {
        return (uint8_t)touch_locked;
    }

    void Touch_Input_ToggleLock(void)
    {
        ++lock_toggles;
        touch_locked = touch_locked ? 0 : 1;
    }

    /* Strong overrides of the weak placeholder hooks in panel_key.c: they are
     * what "the gesture was recognised" has to be observed through, and they
     * are the seam a later step replaces with the real switches. */
    void Panel_Key_OnBleToggle(void)
    {
        ++ble_calls;
    }

    void Panel_Key_OnMidiToggle(void)
    {
        ++midi_calls;
    }

    /* Runs one main-loop pass exactly as both shipped loops do. */
    static void LoopPass(void)
    {
        Key_Input_Service();
        Panel_Key_Service();
    }

    int main(int argc, char **argv)
    {
        uint32_t hold_ms;
        uint32_t t;
        int i;
        uint8_t last_seen = 0xFFU;
        int spawns[8];
        int nspawns = 0;
        uint8_t action_of[8];
        int ack_at_release;

        if (argc < 2) {
            return 2;
        }
        hold_ms = (uint32_t)strtoul(argv[1], NULL, 10);

        Key_Input_Init();
        Panel_Key_Init();

        /* 200 ms of released idle first: the debounce has to settle on "not
         * pressed" before the scenario starts, otherwise the harness would be
         * measuring its own start-up transient. */
        for (t = 0; t < 200u; ++t) {
            for (i = 0; i < 500; ++i) {
                LoopPass();
            }
            ++now_ms;
        }

        ack_count = 0;
        lock_toggles = 0;
        ble_calls = 0;
        midi_calls = 0;
        last_seen = Panel_Key_LastAction();

        /* Press, hold for hold_ms, release, then keep looping well past the
         * release so anything that fires "on the next service call" or "every
         * pass" has all the room it needs to show up. */
        pin_pressed = 1;
        for (t = 0; t < hold_ms; ++t) {
            for (i = 0; i < 500; ++i) {
                uint8_t now_action;

                LoopPass();
                now_action = Panel_Key_LastAction();
                if (now_action != last_seen) {
                    if (nspawns < 8) {
                        spawns[nspawns] = (int)t;
                        action_of[nspawns] = now_action;
                    }
                    ++nspawns;
                    last_seen = now_action;
                }
            }
            ++now_ms;
        }

        pin_pressed = 0;
        ack_at_release = ack_count;
        for (t = 0; t < 400u; ++t) {
            for (i = 0; i < 500; ++i) {
                uint8_t now_action;

                LoopPass();
                now_action = Panel_Key_LastAction();
                if (now_action != last_seen) {
                    if (nspawns < 8) {
                        spawns[nspawns] = (int)t;
                        action_of[nspawns] = now_action;
                    }
                    ++nspawns;
                    last_seen = now_action;
                }
            }
            ++now_ms;
        }

        /* Machine-readable: spawn count, then ms/action pairs, then the tallies
         * the individual assertions look at. */
        printf("spawns %d\\n", nspawns);
        for (i = 0; i < nspawns && i < 8; ++i) {
            printf("spawn %d %d\\n", spawns[i], (int)action_of[i]);
        }
        printf("lock_toggles %d\\n", lock_toggles);
        printf("ble_calls %d\\n", ble_calls);
        printf("midi_calls %d\\n", midi_calls);
        printf("acks_before_release %d\\n", ack_at_release);
        printf("last_action %d\\n", (int)Panel_Key_LastAction());
        return 0;
    }
    """
)

ACTION_NONE = 0
ACTION_LOCK = 1
ACTION_BLE = 2
ACTION_MIDI = 3


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        path = shutil.which(candidate)
        if path:
            return path
    return None


class _Base(unittest.TestCase):
    extra_defs = ()
    radio_build = True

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
        ):
            with open(os.path.join(stub_dir, name), "w") as fh:
                fh.write(body)

        harness_c = os.path.join(cls.tmp, "harness.c")
        with open(harness_c, "w") as fh:
            fh.write(HARNESS)

        cls.binary = os.path.join(cls.tmp, "panel_key_test")
        cmd = [cls.cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
               "-I", stub_dir, "-I", DAP]
        cmd.extend(cls.extra_defs)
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

    def _run(self, hold_ms):
        out = subprocess.run([self.binary, str(hold_ms)],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        fields = {}
        spawns = []
        for line in out.stdout.splitlines():
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "spawn" and len(parts) == 3:
                spawns.append((int(parts[1]), int(parts[2])))
            elif len(parts) == 2:
                fields[parts[0]] = int(parts[1])
        fields["spawns"] = spawns
        return fields


class PanelKeyRadioTest(_Base):
    """The VCP runtime's gesture vocabulary: all three tiers."""

    def test_short_press_locks(self):
        r = self._run(100)
        self.assertEqual(r["lock_toggles"], 1,
                         "one 100 ms press produced %d lock toggles: %r"
                         % (r["lock_toggles"], r))
        self.assertEqual(r["ble_calls"], 0, r)
        self.assertEqual(r["midi_calls"], 0, r)
        self.assertEqual(r["last_action"], ACTION_LOCK, r)

    def test_short_press_does_not_repeat(self):
        """The release edge must be consumed once, not replayed per loop pass.

        This is the assertion that fails if Key_Input_Released() stops being
        read-and-clear (or if panel_key.c acts on the level instead of the
        edge): with 500 loop passes per millisecond the lock would flip tens of
        thousands of times instead of once.
        """
        r = self._run(100)
        self.assertEqual(len(r["spawns"]), 1,
                         "one short press produced %d actions: %r"
                         % (len(r["spawns"]), r["spawns"]))
        self.assertEqual(r["lock_toggles"], 1, r)

    def test_1600ms_press_is_radio(self):
        r = self._run(1600)
        self.assertEqual(r["ble_calls"], 1, r)
        self.assertEqual(r["midi_calls"], 0, r)
        self.assertEqual(r["lock_toggles"], 0, r)
        self.assertEqual(r["last_action"], ACTION_BLE, r)
        self.assertEqual(len(r["spawns"]), 1,
                         "one long press produced %d actions: %r"
                         % (len(r["spawns"]), r["spawns"]))

    def test_3200ms_press_is_midi(self):
        r = self._run(3200)
        self.assertEqual(r["midi_calls"], 1, r)
        self.assertEqual(r["ble_calls"], 0, r)
        self.assertEqual(r["lock_toggles"], 0, r)
        self.assertEqual(r["last_action"], ACTION_MIDI, r)
        self.assertEqual(len(r["spawns"]), 1,
                         "one long press produced %d actions: %r"
                         % (len(r["spawns"]), r["spawns"]))

    def test_tier_crossings_flash_while_held(self):
        """Each tier crossed during the hold flashes exactly once.

        Anything above 2 would mean the crossing latch is not consulted and the
        backlight flashes on every pass of the hold, which is useless feedback.
        Anything below 2 for a 3200 ms hold means a tier was skipped.
        """
        r = self._run(3200)
        self.assertEqual(r["acks_before_release"], 2, r)

    def test_short_hold_flashes_nothing(self):
        r = self._run(100)
        self.assertEqual(r["acks_before_release"], 0, r)


class PanelKeyNoRadioTest(_Base):
    """lights_touch: the key's long tiers do not exist in this image."""

    extra_defs = ("-DPANEL_KEY_NO_RADIO",)

    def test_short_press_still_locks(self):
        r = self._run(100)
        self.assertEqual(r["lock_toggles"], 1, r)
        self.assertEqual(r["last_action"], ACTION_LOCK, r)

    def test_1600ms_press_is_ignored(self):
        r = self._run(1600)
        self.assertEqual(r["ble_calls"], 0, r)
        self.assertEqual(r["midi_calls"], 0, r)
        self.assertEqual(r["lock_toggles"], 0,
                         "a long press must not fall back to the lock: %r" % (r,))
        self.assertEqual(r["last_action"], ACTION_NONE, r)

    def test_3200ms_press_is_ignored(self):
        r = self._run(3200)
        self.assertEqual(r["ble_calls"], 0, r)
        self.assertEqual(r["midi_calls"], 0, r)
        self.assertEqual(r["lock_toggles"], 0, r)
        self.assertEqual(r["last_action"], ACTION_NONE, r)
        # Not one backlight flash either: acknowledging a switch this image
        # does not have would be a lie the user cannot distinguish from one.
        self.assertEqual(r["acks_before_release"], 0, r)


if __name__ == "__main__":
    unittest.main()
