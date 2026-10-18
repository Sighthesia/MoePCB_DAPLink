"""Host-side tests for the diagnostic decoders in ``ble_diag_read.py``.

These cover the Observer readout (vendor command 0x16) that
``usb-dap-native-runtime-observe`` publishes, plus a drift gate between that
decoder and the firmware header, so the two cannot silently disagree.  No
hardware and no ``bleak`` are required.
"""

import os
import re
import unittest

from firmware.tools import ble_diag_read as diag

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OBSERVER_HEADER = os.path.join(REPO_ROOT, "firmware", "dap",
                               "moepcb_ble_observer.h")


def observer_response(words, framing=b"\x80"):
    """Build a fake 0x16 reply: optional framing byte, magic, then 15 u32 LE."""
    body = b"\x5C" + b"".join(word.to_bytes(4, "little") for word in words)
    return framing + body


def sample_words():
    words = [0] * 15
    for index in range(len(words)):
        words[index] = 0x100 + index
    # last result: stack-order address e0 4e 7a 1c f9 3d, RSSI -54 dBm, 5 bytes
    words[8] = 0xCA          # -54 as uint8
    words[9] = 1             # random address type
    words[10] = int.from_bytes(bytes((0xE0, 0x4E, 0x7A, 0x1C)), "little")
    words[11] = int.from_bytes(bytes((0xF9, 0x3D)), "little")
    words[12] = 5
    words[13] = int.from_bytes(b"\x02\x01\x06\x03", "little")
    words[14] = int.from_bytes(b"\xc0\x01\x00\x00", "little")
    return words


class ObserverDecodeTests(unittest.TestCase):
    def test_decodes_all_fifteen_words(self):
        words = sample_words()

        decoded = diag.read_observer(observer_response(words))

        self.assertEqual(decoded, words)

    def test_finds_the_magic_past_a_framing_byte(self):
        words = sample_words()

        decoded = diag.read_observer(observer_response(words, framing=b"\x00\x80"))

        self.assertEqual(decoded, words)

    def test_wrong_magic_is_not_decoded(self):
        response = observer_response(sample_words(), framing=b"").replace(
            b"\x5C", b"\x5B", 1)

        self.assertIsNone(diag.read_observer(response))

    def test_short_payload_is_not_decoded(self):
        self.assertIsNone(diag.read_observer(b"\x80\x5C\x00\x00\x00"))
        self.assertIsNone(diag.read_observer(None))

    def test_describe_renders_status_address_rssi_and_adv_data(self):
        words = sample_words()
        words[0] = 0                        # init SUCCESS
        words[1] = 0                        # device start SUCCESS
        words[2] = 0                        # queue SUCCESS
        words[3] = 0                        # discovery start SUCCESS
        words[5] = 42                       # 42 device info events

        lines = diag.describe_observer(words)
        text = "\n".join(lines)

        self.assertIn("init_status          SUCCESS", text)
        self.assertIn("device_info_events   42", text)
        self.assertIn("last_rssi            -54 dBm", text)
        self.assertIn("last_addr_bytes      e0 4e 7a 1c f9 3d", text)
        self.assertIn("02 01 06 03 c0", text)

    def test_describe_names_a_rejected_init_status(self):
        words = sample_words()
        words[0] = 0x11                     # bleAlreadyInRequestedMode

        text = "\n".join(diag.describe_observer(words))

        self.assertIn("bleAlreadyInRequestedMode", text)

    def test_describe_reports_a_missing_tmos_task(self):
        words = sample_words()
        words[2] = diag.OBSERVER_QUEUE_NO_TASK

        text = "\n".join(diag.describe_observer(words))

        self.assertIn("no TMOS task", text)


class FieldLayoutDriftTests(unittest.TestCase):
    """The decoder's field list must match the firmware enum, in order."""

    def _header_text(self):
        with open(OBSERVER_HEADER, "r", encoding="utf-8") as handle:
            return handle.read()

    def _enum_names(self):
        text = self._header_text()
        body = re.search(r"enum\s*\{(.*?)\};", text, re.S)
        self.assertIsNotNone(body, "no enum found in moepcb_ble_observer.h")
        uncommented = re.sub(r"/\*.*?\*/", "", body.group(1), flags=re.S)
        names = []
        for match in re.finditer(r"MOEPCB_BLE_OBS_([A-Z0-9_]+)", uncommented):
            name = match.group(1).lower()
            if name not in names:
                names.append(name)
        return names

    def test_decoder_fields_match_the_firmware_enum(self):
        self.assertEqual(self._enum_names(), diag.OBSERVER_FIELDS)

    def test_decoder_field_count_matches_the_header_count(self):
        text = self._header_text()
        match = re.search(r"#define\s+MOEPCB_BLE_OBSERVER_DIAG_COUNT\s+(\d+)U",
                          text)
        self.assertIsNotNone(match, "no DIAG_COUNT define in the header")
        self.assertEqual(int(match.group(1)), len(diag.OBSERVER_FIELDS))

    def test_firmware_readout_lists_fifteen_words(self):
        # The vendor command copies 15 words; the header count is the contract.
        self.assertEqual(len(diag.OBSERVER_FIELDS), 15)


if __name__ == "__main__":
    unittest.main()
