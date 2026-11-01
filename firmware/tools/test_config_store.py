#!/usr/bin/env python3
"""test_config_store.py - host build of config_store.c, checking the record rules.

What it protects
----------------
The power-off memory record lives in the same flash the firmware runs from, so a
mistake here is not a cosmetic one: adopting a half-written page means booting on
a mixture of old and new settings, and rejecting a good page means the user's
settings silently stop surviving power cycles -- both look like "the menu is
buggy" rather than like a storage bug.

Three rules are worth a test each, and each has a wrong-but-plausible
implementation that this catches:

  blank chip / no record    Config_Store_Load() must return 0 AND leave *out
                            zeroed. A version that returns 0 but only fills the
                            fields it managed to read hands the caller whatever
                            was on the stack.

  torn write                A record whose CRC does not match must be rejected,
                            even though its magic, version and size are intact.
                            Checking only the header is the natural shortcut and
                            it is exactly what a power loss in the middle of the
                            program loop produces.

  round trip                What is saved is what is loaded, field for field, and
                            the CRC field itself is not part of its own input.

This compiles the real firmware/dap/config_store.c against a stub ch32v20x.h that
backs the "flash" with a RAM buffer, so it runs on the host with no board.

Usage:
    python3 -m unittest firmware/tools/test_config_store.py -v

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
CONFIG_STORE_C = os.path.join(DAP, "config_store.c")

# config_store.c includes both headers: ch32v20x.h for the types and
# ch32v20x_flash.h for the driver. Two stubs, mirroring that split -- a single
# combined stub would hide a missing include, which is exactly the mistake this
# test caught when the real headers were first used.
# config_store.c masks interrupts around the erase/program sequence through
# PFIC's IENR/IRER (the radio's vectors and library code live in the flash being
# erased, so an interrupt arriving mid-erase wedges the controller). The stub
# needs those two registers for the module to compile; the host never runs the
# sequence, so plain memory is enough.
STUB_HEADER = textwrap.dedent(
    """\
    #ifndef STUB_CH32V20X_H
    #define STUB_CH32V20X_H
    #include <stdint.h>

    typedef struct {
        volatile uint32_t ISR[8];
        volatile uint32_t IENR[8];
        volatile uint32_t IRER[8];
    } PFIC_Type;

    extern PFIC_Type stub_pfic;
    #define NVIC (&stub_pfic)

    /* The flash interface registers, for Config_Store_FlashRegs(). Only STATR
     * and CTLR are ever read, and the host never performs a real flash cycle. */
    typedef struct {
        volatile uint32_t STATR;
        volatile uint32_t CTLR;
    } FLASH_Type;

    extern FLASH_Type stub_flash;
    #define FLASH (&stub_flash)
    #endif
    """
)

STUB_FLASH_HEADER = textwrap.dedent(
    """\
    #ifndef STUB_CH32V20X_FLASH_H
    #define STUB_CH32V20X_FLASH_H
    #include <stdint.h>

    typedef enum { FLASH_BUSY = 1, FLASH_ERROR_PG, FLASH_ERROR_WRP,
                   FLASH_COMPLETE, FLASH_TIMEOUT } FLASH_Status;

    #define FLASH_FLAG_EOP      ((uint32_t)0x20)
    #define FLASH_FLAG_WRPRTERR ((uint32_t)0x10)

    void FLASH_Unlock(void);
    void FLASH_Lock(void);
    void FLASH_ClearFlag(uint32_t flags);
    /* uintptr_t, not uint32_t: the host is 64-bit, so a 32-bit parameter would
     * truncate the harness page's address. On the target the two are the same
     * width, which is why the real driver takes uint32_t. */
    FLASH_Status FLASH_ErasePage(uintptr_t address);
    FLASH_Status FLASH_ProgramWord(uintptr_t address, uint32_t data);
    FLASH_Status FLASH_WaitForLastOperation(uint32_t Timeout);

    /* Host-only: the address macro points at the harness's RAM page. */
    const uint32_t *cfg_page_address(void);
    #endif
    """
)

# The harness backs the config page with a RAM array and points the record
# address at it, so the module under test is the real one and only the vendor
# flash calls are replaced.
#
# The array is deliberately NOT zero-initialised to a valid record: it starts as
# 0xFF, which is what an erased page reads as on the part. That makes the "blank
# chip" case the initial state rather than something the test has to construct.
HARNESS = textwrap.dedent(
    """\
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>
    #include "ch32v20x.h"
    #include "ch32v20x_flash.h"
    #include "config_store.h"

    /* One page, matching CIRNO_CONFIG_FLASH_PAGE. */
    static uint32_t g_flash[1024];

    PFIC_Type stub_pfic;
    FLASH_Type stub_flash;

    /* Set by the tests to simulate a flash that fails partway through. */
    static int g_fail_after = -1;
    static int g_program_count;

    const uint32_t *cfg_page_address(void) { return g_flash; }

    void FLASH_Unlock(void) {}
    void FLASH_Lock(void) {}
    void FLASH_ClearFlag(uint32_t flags) { (void)flags; }

    FLASH_Status FLASH_ErasePage(uintptr_t address)
    {
        (void)address;
        memset(g_flash, 0xFF, sizeof(g_flash));
        g_program_count = 0;
        return FLASH_COMPLETE;
    }

    FLASH_Status FLASH_WaitForLastOperation(uint32_t Timeout)
    {
        (void)Timeout;
        return FLASH_COMPLETE;
    }

    FLASH_Status FLASH_ProgramWord(uintptr_t address, uint32_t data)
    {
        /* The stub ignores `address` and writes sequentially: config_store.c
         * always programs the whole record in order, so a sequential model
         * catches an off-by-one in the loop index as a mismatch after
         * read-back, which is what the real part would do. */
        (void)address;
        if (g_fail_after >= 0 && g_program_count >= g_fail_after) {
            return FLASH_ERROR_PG;
        }
        if (g_program_count < 1024) {
            g_flash[g_program_count] = data;
        }
        ++g_program_count;
        return FLASH_COMPLETE;
    }

    /* Bridge: config_store.c reads CIRNO_CONFIG_FLASH_ADDR directly, which on
     * the host would be a wild pointer. The build wraps it with a macro that
     * points at the RAM page above -- see the compiler invocation below -- so no
     * source change is needed and the real code path is what gets exercised. */

    int main(void)
    {
        cirno_config_t cfg;
        cirno_config_t back;
        int failures = 0;

        /* ---- 1. blank chip is "nothing remembered", and *out is zeroed ---- */
        memset(&cfg, 0xAA, sizeof(cfg));
        if (Config_Store_Load(&cfg) != 0) {
            printf("FAIL: blank page reported a valid record\\n");
            ++failures;
        }
        {
            const uint8_t *bytes = (const uint8_t *)&cfg;
            size_t i;
            int nonzero = 0;
            for (i = 0; i < sizeof(cfg); ++i) {
                if (bytes[i] != 0) {
                    nonzero = 1;
                }
            }
            if (nonzero) {
                printf("FAIL: rejected record left the caller's buffer dirty\\n");
                ++failures;
            }
        }

        /* ---- 1b. the record's padding must not carry stack garbage -------- */
        /* cirno_config_t has a hole before `reserved` (six uint8 fields end at
         * offset 18, the uint32 after them needs 4-byte alignment) and the CRC
         * covers sizeof(cirno_config_t). Config_Store_Defaults() therefore has
         * to byte-zero the whole struct, not just assign fields.
         *
         * This is the bug that shipped: the hole held whatever the caller's
         * stack had (measured on the board as 0x7F64), so two records with
         * identical settings produced different CRCs. That defeated the
         * "already identical, skip the erase" test -- every save re-erased the
         * page -- and made a record written by one build fail to verify under
         * another.
         *
         * The check: fill the struct with a marker pattern, then Defaults() it,
         * and require every byte to be zero except the ones the function is
         * documented to set. Any hole left holding 0xCD fails here. */
        {
            uint8_t *raw = (uint8_t *)&cfg;
            uint8_t expected[sizeof(cirno_config_t)];
            size_t i;
            int dirty = 0;

            memset(&cfg, 0xCD, sizeof(cfg));
            Config_Store_Defaults(&cfg);

            memset(expected, 0, sizeof(expected));
            /* magic, version, size, then ble_advertising = 1 (offset 12..17
             * hold remember/pattern/brightness/ble/usb/locked). */
            expected[0] = 0x45; expected[1] = 0x4F;
            expected[2] = 0x4D; expected[3] = 0x43;
            expected[4] = 0x01;
            expected[6] = (uint8_t)sizeof(cirno_config_t);
            expected[15] = 1;   /* ble_advertising */

            for (i = 0; i < sizeof(expected); ++i) {
                if (raw[i] != expected[i]) {
                    dirty = 1;
                }
            }
            if (dirty) {
                size_t j;
                printf("FAIL: Defaults() left bytes the caller did not ask for "
                       "(padding?): ");
                for (j = 0; j < sizeof(expected); ++j) {
                    if (raw[j] != expected[j]) {
                        printf("[%zu]=0x%02X ", j, raw[j]);
                    }
                }
                putchar(10);
                ++failures;
            }
        }

        /* ---- 1c. identical settings must produce an identical CRC --------- */
        /* The consequence of the padding bug, tested directly: two Defaults()
         * calls from differently-dirtied memory have to serialise the same. */
        {
            cirno_config_t a;
            cirno_config_t b;
            uint8_t page_a[sizeof(cirno_config_t)];
            size_t i;

            memset(&a, 0x11, sizeof(a));
            memset(&b, 0xEE, sizeof(b));
            Config_Store_Defaults(&a);
            Config_Store_Defaults(&b);
            if (memcmp(&a, &b, sizeof(a)) != 0) {
                printf("FAIL: two Defaults() calls differ byte for byte");
                putchar(10);
                ++failures;
            }
            (void)page_a; (void)i;
        }

        /* ---- 2. round trip ------------------------------------------------ */
        Config_Store_Defaults(&cfg);
        cfg.remember_enabled = 1;
        cfg.pattern          = 3;
        cfg.brightness       = 2;
        cfg.ble_advertising  = 0;
        cfg.usb_personality  = 1;
        cfg.touch_locked     = 1;

        if (Config_Store_Save(&cfg) != 1) {
            printf("FAIL: save reported failure\\n");
            ++failures;
        }
        if (Config_Store_Load(&back) != 1) {
            printf("FAIL: saved record did not load\\n");
            ++failures;
        } else if (back.remember_enabled != 1 || back.pattern != 3 ||
                   back.brightness != 2 || back.ble_advertising != 0 ||
                   back.usb_personality != 1 || back.touch_locked != 1) {
            printf("FAIL: round trip changed a field\\n");
            ++failures;
        }

        /* ---- 2b. the struct's tail must NOT affect the CRC ---------------- */
        /* The CRC covers only the meaningful fields (offsets 0..17); everything
         * from 18 to sizeof() is a hole plus `reserved`. This has to be true
         * even for a record that came off flash with a dirty hole, because
         * Load() copies the page verbatim into the struct -- so a CRC over
         * sizeof() would inherit a previous session's stack garbage and never
         * match.
         *
         * Constructing it directly: two records with identical settings but
         * different tail bytes must both be accepted after being written and
         * read back. If the CRC covered the tail, the second would be rejected.
         */
        {
            cirno_config_t a;
            cirno_config_t b;
            uint8_t *tail;

            Config_Store_Defaults(&a);
            a.remember_enabled = 1;
            a.pattern = 2;
            if (Config_Store_Save(&a) != 1) {
                printf("FAIL: baseline save failed");
                putchar(10);
                ++failures;
            } else if (Config_Store_Load(&b) != 1) {
                printf("FAIL: baseline record did not load");
                putchar(10);
                ++failures;
            } else {
                /* Dirty the tail in the stored page, leaving the settings
                 * alone. The record must still validate. */
                tail = (uint8_t *)g_flash;
                tail[18] ^= 0xFF;
                tail[19] ^= 0xFF;
                if (Config_Store_Load(&b) != 1) {
                    printf("FAIL: dirty struct tail rejected the record "
                           "(CRC must not cover padding)");
                    putchar(10);
                    ++failures;
                } else if (b.pattern != 2 || b.remember_enabled != 1) {
                    printf("FAIL: settings changed by a dirty tail");
                    putchar(10);
                    ++failures;
                }
            }
        }

        /* ---- 3. torn write: intact header, wrong CRC ---------------------- */
        /* Flip one payload bit in the stored copy without touching the header,
         * which is what a reset midway through the program loop leaves.
         *
         * The word index has to be inside the CRC's span: word 0 is magic,
         * word 1 is version/size, word 2 is the CRC, and word 3 holds the first
         * four setting bytes (offset 12..15). The CRC deliberately stops at
         * offset 18, so flipping word 4 (offset 16..19) would land on two
         * setting bytes plus the struct's padding and is NOT a reliable
         * corruption -- see the padding case above for why the tail is
         * excluded. Flip word 3, which is entirely settings. */
        g_flash[3] ^= 0x00000100U;
        memset(&back, 0x55, sizeof(back));
        if (Config_Store_Load(&back) != 0) {
            printf("FAIL: corrupted record was accepted\\n");
            ++failures;
        }

        /* ---- 4. a failed program must be reported, not swallowed ---------- */
        Config_Store_Defaults(&cfg);
        cfg.remember_enabled = 1;
        cfg.pattern = 4;
        g_fail_after = 2;
        if (Config_Store_Save(&cfg) != 0) {
            printf("FAIL: failed program reported success\\n");
            ++failures;
        }
        g_fail_after = -1;

        /* ---- 5. saving the same record twice is a no-op ------------------- */
        Config_Store_Defaults(&cfg);
        cfg.remember_enabled = 1;
        cfg.pattern = 2;
        if (Config_Store_Save(&cfg) != 1 || Config_Store_Save(&cfg) != 1) {
            printf("FAIL: idempotent save reported failure\\n");
            ++failures;
        }
        if (Config_Store_Load(&back) != 1 || back.pattern != 2) {
            printf("FAIL: idempotent save changed the record\\n");
            ++failures;
        }

        if (failures == 0) {
            printf("ALL PASS\\n");
        }
        return failures != 0;
    }
    """
)


def find_cc():
    for name in ("cc", "gcc", "clang"):
        path = shutil.which(name)
        if path:
            return path
    return None


class ConfigStoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = find_cc()
        if cls.cc is None:
            raise unittest.SkipTest("no host C compiler")
        cls.tmp = tempfile.mkdtemp(prefix="cirno-config-store-")
        stub_dir = os.path.join(cls.tmp, "stub")
        os.makedirs(stub_dir, exist_ok=True)
        with open(os.path.join(stub_dir, "ch32v20x.h"), "w") as handle:
            handle.write(STUB_HEADER)
        with open(os.path.join(stub_dir, "ch32v20x_flash.h"), "w") as handle:
            handle.write(STUB_FLASH_HEADER)
        harness = os.path.join(cls.tmp, "harness.c")
        with open(harness, "w") as handle:
            handle.write(HARNESS)
        cls.binary = os.path.join(cls.tmp, "harness")
        # CONFIG_ADDR points at the harness's RAM page instead of 0x0003F000.
        compile_cmd = [
            cls.cc,
            "-std=c99",
            "-Wall",
            "-Wextra",
            "-Werror",
            # The address macro is a 32-bit integer, as it is on the target. The
            # host is 64-bit, so casting it to a pointer is a size mismatch
            # here and only here -- suppressing it keeps the module compiling
            # with warnings-as-errors on the target unchanged.
            "-Wno-int-to-pointer-cast",
            "-Wno-pointer-to-int-cast",
            "-o",
            cls.binary,
            harness,
            CONFIG_STORE_C,
            "-I",
            stub_dir,
            "-I",
            DAP,
            # CONFIG_ADDR points at the harness's RAM page instead of 0x0003F000.
            # Note the cast order: on this 64-bit host the address has to stay a
            # pointer (no uint32_t round trip) or it gets truncated and the module
            # dereferences garbage. That is a property of the test harness only --
            # on the target the macro really is a 32-bit integer constant.
            f"-DCIRNO_CONFIG_FLASH_ADDR=((uintptr_t)cfg_page_address())",
            "-DCIRNO_CONFIG_FLASH_PAGE=4096U",
        ]
        result = subprocess.run(compile_cmd, capture_output=True, text=True)
        if result.returncode != 0:
            raise AssertionError(
                "config_store.c failed to compile:\n" + result.stdout + result.stderr
            )

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "tmp", None):
            shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_record_rules(self):
        result = subprocess.run([self.binary], capture_output=True, text=True)
        self.assertEqual(
            result.returncode,
            0,
            "config_store behaviour check failed:\n" + result.stdout + result.stderr,
        )
        self.assertIn("ALL PASS", result.stdout)


if __name__ == "__main__":
    unittest.main()
