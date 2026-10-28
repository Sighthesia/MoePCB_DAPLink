#!/usr/bin/env python3
"""test_key_input.py - host build of key_input.c, checking the edge is one-shot.

What it protects
----------------
Key_Input_Pressed() is read from a main loop that spins tens of thousands of
times per 20 ms service period. If the rising edge is a flag that survives until
the *next* Key_Input_Service() call instead of being consumed by the first read,
every loop iteration between two polls sees the same edge and fires again. With
one physical press that turned the touch lock on and off ten thousand times, so
the lock state ended up wherever the loop happened to stop -- the button looked
completely dead, and no amount of staring at the debounce code would have shown
it.

This compiles the real firmware/dap/key_input.c against a stub ch32v20x.h and a
hand-driven clock, so it runs on the host with no board. It is deliberately a
compile-and-run test rather than a C unit test in the tree: key_input.c is a
single translation unit with two dependencies (the GPIO read and the animation
millisecond clock), which is small enough to fake and too easy to fake wrongly to
leave untested.

Usage:
    python3 -m unittest firmware/tools/test_key_input.py -v
    python3 firmware/tools/test_key_input.py -v

Requires a host C compiler (cc). Skipped, not failed, when there is none.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DAP = os.path.join(os.path.dirname(HERE), "dap")
KEY_INPUT_C = os.path.join(DAP, "key_input.c")

STUB_HEADER = textwrap.dedent(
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

ANIMATION_HEADER = textwrap.dedent(
    """\
    #ifndef STUB_LED_ANIMATION_H
    #define STUB_LED_ANIMATION_H
    #include <stdint.h>
    uint32_t LED_Animation_Millis(void);
    #endif
    """
)

# The harness advances a 1 ms clock, pressing at 10 ms and releasing at 120 ms,
# and spins the main loop a realistic number of times inside each millisecond.
# 500 iterations per ms is conservative: the real cooperative loop also runs USB
# and DAP service, so it is far above that on an idle frame and still well above
# one iteration per service period.
HARNESS = textwrap.dedent(
    """\
    #include <stdint.h>
    #include <stdio.h>
    #include "ch32v20x.h"
    #include "key_input.h"

    static GPIO_TypeDef g_port;
    GPIO_TypeDef *stub_gpiob = &g_port;

    static uint32_t now_ms;
    static int pin_pressed;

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

    /* Active-HIGH button, matching the measured board: pressing ties the net to
     * 3.3 V, and R25 pulls it back to 0 when released. The driver's default
     * polarity must agree with this or the test would be exercising a board that
     * does not exist. */
    uint8_t GPIO_ReadInputDataBit(GPIO_TypeDef *port, uint16_t pin)
    {
        (void)port;
        (void)pin;
        return pin_pressed ? Bit_SET : Bit_RESET;
    }

    uint32_t LED_Animation_Millis(void)
    {
        return now_ms;
    }

    int main(void)
    {
        int presses = 0;
        uint32_t t;
        int i;

        Key_Input_Init();

        for (t = 0; t < 200u; ++t) {
            if (t == 10u) {
                pin_pressed = 1;
            }
            if (t == 120u) {
                pin_pressed = 0;
            }
            for (i = 0; i < 500; ++i) {
                Key_Input_Service();
                if (Key_Input_Pressed()) {
                    ++presses;
                }
            }
            ++now_ms;
        }

        /* A second press must still be reported, or "read and clear" would have
         * turned the button into a one-shot for its whole lifetime. */
        for (t = 0; t < 100u; ++t) {
            if (t == 10u) {
                pin_pressed = 1;
            }
            if (t == 60u) {
                pin_pressed = 0;
            }
            for (i = 0; i < 500; ++i) {
                Key_Input_Service();
                if (Key_Input_Pressed()) {
                    ++presses;
                }
            }
            ++now_ms;
        }

        printf("%d\\n", presses);
        return 0;
    }
    """
)


def _cc():
    for candidate in ("cc", "gcc", "clang"):
        path = shutil.which(candidate)
        if path:
            return path
    return None


class KeyInputEdgeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = _cc()
        if cls.cc is None:
            raise unittest.SkipTest("no host C compiler (cc/gcc/clang) on PATH")

        cls.tmp = tempfile.mkdtemp(prefix="key_input_test_")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir)

        with open(os.path.join(stub_dir, "ch32v20x.h"), "w") as fh:
            fh.write(STUB_HEADER)
        with open(os.path.join(stub_dir, "led_animation.h"), "w") as fh:
            fh.write(ANIMATION_HEADER)

        harness_c = os.path.join(cls.tmp, "harness.c")
        with open(harness_c, "w") as fh:
            fh.write(HARNESS)

        cls.binary = os.path.join(cls.tmp, "key_input_test")
        build = subprocess.run(
            [cls.cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
             "-I", stub_dir, "-I", DAP,
             harness_c, KEY_INPUT_C, "-o", cls.binary],
            capture_output=True, text=True,
        )
        if build.returncode != 0:
            raise AssertionError(
                "key_input.c does not build against the stub:\n%s" % build.stderr
            )

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "tmp", None):
            shutil.rmtree(cls.tmp, ignore_errors=True)

    def _run(self):
        out = subprocess.run([self.binary], capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        return int(out.stdout.strip())

    def test_one_press_yields_exactly_one_event(self):
        """Two physical presses, each reported once -- not once per loop pass."""
        self.assertEqual(self._run(), 2)

    def test_rebuilt_binary_is_stable(self):
        """Same result twice: no state leaking between runs."""
        self.assertEqual(self._run(), self._run())


if __name__ == "__main__":
    unittest.main()
