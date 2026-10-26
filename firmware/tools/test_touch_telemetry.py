#!/usr/bin/env python3
"""test_touch_telemetry.py - the two wire revisions of the telemetry stream.

What it protects
----------------
touch_telemetry.py has to read both revisions: 1 (up to 0x5C001000-style
act-only rows) and 2 (same row with the lock column appended by the PB8 key
work). The failure this guards against is silent -- a v2 row rejected as
"malformed" makes the script report "no samples" and the operator concludes the
firmware does not stream, and a v1 row accepted with a phantom lock reads as
"the pads are locked" on hardware that has no key at all.

Usage:
    python3 -m unittest firmware/tools/test_touch_telemetry.py -v
    python3 firmware/tools/test_touch_telemetry.py -v
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import touch_telemetry as tt  # noqa: E402


class ParseSampleTest(unittest.TestCase):
    def test_revision_1_row_has_no_lock(self):
        line = "D,1200,800,900,1000,790,880,990,10,20,10,5"
        self.assertEqual(len(line.split(",")), 12)  # the shape the parser needs
        row = tt.parse_sample(line)
        self.assertIsNotNone(row)
        self.assertEqual(len(row), 11)
        self.assertEqual(row[tt.ROW_ACT], 5)
        self.assertIsNone(tt.lock_state(row))

    def test_revision_2_row_carries_the_lock(self):
        row = tt.parse_sample(
            "D,1200,800,900,1000,790,880,990,10,20,10,5,1")
        self.assertIsNotNone(row)
        self.assertEqual(len(row), 12)
        self.assertEqual(row[tt.ROW_ACT], 5)
        self.assertEqual(tt.lock_state(row), 1)

    def test_revision_2_unlocked_is_zero_not_none(self):
        row = tt.parse_sample(
            "D,1200,800,900,1000,790,880,990,10,20,10,0,0")
        self.assertEqual(tt.lock_state(row), 0)
        # 0 and None must stay distinguishable: "unlocked" vs "no such column".
        self.assertIsNotNone(tt.lock_state(row))

    def test_negative_delta_survives(self):
        row = tt.parse_sample(
            "D,1200,800,900,1000,790,880,990,10,-274,10,0,0")
        self.assertEqual(row[tt.ROW_DELTA + 1], -274)

    def test_bad_rows_are_rejected(self):
        # Field-count boundaries are written out rather than derived: a row one
        # field short must not be read as a v1 row with a dropped column.
        bad = (
            "D,1200,800,900,1000,790,880,990,10,20,10",          # 10 fields
            "D,1200,800,900,1000,790,880,990,10,20,10,0,0,0",    # 14 fields
            "D,1200,800,900,1000,790,880,990,10,20,10,x,0",
            "D,,,",
        )
        for line in bad:
            self.assertIsNone(tt.parse_sample(line), line)


class ReaderTest(unittest.TestCase):
    """The Reader's line splitter, without a serial port."""

    def _reader_with(self, text):
        reader = tt.Reader(None)
        reader.buf += text.encode("ascii")
        # Short-circuit the select/read pump: the bytes are already buffered.
        reader._pump = lambda timeout: False
        return reader

    def test_both_revisions_in_one_stream(self):
        reader = self._reader_with(
            "# cirno-touch-telemetry 1 cfg=thr=200\r\n"
            "D,1000,1,2,3,1,2,3,0,0,0,0\r\n"
            "# cirno-touch-telemetry 2 cfg=thr=200\r\n"
            "D,1020,1,2,3,1,2,3,0,0,0,0,1\r\n")
        samples = [p for kind, p in reader.lines() if kind == "sample"]
        self.assertEqual(len(samples), 2)
        self.assertEqual(reader.dropped, 0)
        self.assertIn("2 cfg=", reader.header)
        self.assertIsNone(tt.lock_state(samples[0]))
        self.assertEqual(tt.lock_state(samples[1]), 1)

    def test_garbage_between_lines_is_counted_not_fatal(self):
        reader = self._reader_with("hello\r\nD,1,2\r\nD,1,2,3,1,2,3,0,0,0,0,0\r\n")
        samples = [p for kind, p in reader.lines() if kind == "sample"]
        self.assertEqual(len(samples), 1)
        self.assertEqual(reader.dropped, 2)


if __name__ == "__main__":
    unittest.main()
