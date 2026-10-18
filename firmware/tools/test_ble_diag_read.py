"""Host-side tests for the diagnostic decoders in ``ble_diag_read.py``.

These cover the peer-scan readout (vendor command 0x16) that
``usb-dap-native-runtime-observe`` publishes, plus a drift gate between that
decoder and the firmware header, so the two cannot silently disagree.  No
hardware and no ``bleak`` are required.
"""

import os
import re
import unittest

from firmware.tools import ble_diag_read as diag

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PEER_SCAN_HEADER = os.path.join(REPO_ROOT, "firmware", "dap",
                                "moepcb_ble_peerscan.h")


def peer_scan_response(words, framing=b"\x80"):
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


class PeerScanDecodeTests(unittest.TestCase):
    def test_decodes_all_fifteen_words(self):
        words = sample_words()

        decoded = diag.read_peer_scan(peer_scan_response(words))

        self.assertEqual(decoded, words)

    def test_finds_the_magic_past_a_framing_byte(self):
        words = sample_words()

        decoded = diag.read_peer_scan(peer_scan_response(words, framing=b"\x00\x80"))

        self.assertEqual(decoded, words)

    def test_wrong_magic_is_not_decoded(self):
        response = peer_scan_response(sample_words(), framing=b"").replace(
            b"\x5C", b"\x5B", 1)

        self.assertIsNone(diag.read_peer_scan(response))

    def test_short_payload_is_not_decoded(self):
        self.assertIsNone(diag.read_peer_scan(b"\x80\x5C\x00\x00\x00"))
        self.assertIsNone(diag.read_peer_scan(None))

    def test_describe_renders_status_address_rssi_and_adv_data(self):
        words = sample_words()
        words[0] = 0                        # init SUCCESS
        words[1] = 0                        # device start SUCCESS
        words[2] = 0                        # queue SUCCESS
        words[3] = 0                        # discovery start SUCCESS
        words[5] = 42                       # 42 device info events

        lines = diag.describe_peer_scan(words)
        text = "\n".join(lines)

        self.assertIn("init_status          SUCCESS", text)
        self.assertIn("device_info_events   42", text)
        self.assertIn("last_rssi            -54 dBm", text)
        self.assertIn("last_addr_bytes      e0 4e 7a 1c f9 3d", text)
        self.assertIn("02 01 06 03 c0", text)

    def test_describe_names_a_rejected_init_status(self):
        words = sample_words()
        words[0] = 0x11                     # bleAlreadyInRequestedMode

        text = "\n".join(diag.describe_peer_scan(words))

        self.assertIn("bleAlreadyInRequestedMode", text)

    def test_describe_reports_a_missing_tmos_task(self):
        words = sample_words()
        words[2] = diag.PEER_SCAN_QUEUE_NO_TASK

        text = "\n".join(diag.describe_peer_scan(words))

        self.assertIn("no TMOS task", text)

    def test_describe_marks_a_step_that_was_never_reached(self):
        # A status word the firmware never wrote must not read as SUCCESS: that
        # misreading is exactly what the 2026-10-18 Observer attempt produced
        # (device_start_status looked like SUCCESS although the start never ran).
        words = sample_words()
        words[1] = diag.PEER_SCAN_NOT_ATTEMPTED
        words[3] = diag.PEER_SCAN_NOT_ATTEMPTED

        text = "\n".join(diag.describe_peer_scan(words))

        self.assertIn("device_start_status  not attempted", text)
        self.assertIn("disc_start_status    not attempted", text)
        self.assertNotIn("device_start_status  SUCCESS", text)

    def test_notes_flag_the_old_observer_image(self):
        # The image that shipped before the sentinels initialised every status
        # word to 0, so a rejected role plus three zeros is that build, not a
        # successful start. On 2026-10-18 that exact reading came with the board
        # absent from the air, so it must not be summarised as a pass.
        words = sample_words()
        words[0] = 0x18
        for index in range(1, 4):
            words[index] = 0

        note = diag.peer_scan_notes(words)

        self.assertIn("old Observer image", note)

    def test_notes_flag_a_rejected_role_on_the_current_image(self):
        words = sample_words()
        words[0] = 0x18
        for index in range(1, 4):
            words[index] = diag.PEER_SCAN_NOT_ATTEMPTED

        note = diag.peer_scan_notes(words)

        self.assertIsNotNone(note)
        self.assertIn("rejected", note)
        self.assertNotIn("old Observer image", note)

    def test_notes_stay_quiet_when_the_role_started(self):
        # A healthy readout needs no interpretation; printing a note for it
        # would train the reader to ignore notes.
        words = sample_words()
        for index in range(0, 4):
            words[index] = 0

        self.assertIsNone(diag.peer_scan_notes(words))


class FieldLayoutDriftTests(unittest.TestCase):
    """The decoder's field list must match the firmware enum, in order."""

    def _header_text(self):
        with open(PEER_SCAN_HEADER, "r", encoding="utf-8") as handle:
            return handle.read()

    def _enum_names(self):
        text = self._header_text()
        body = re.search(r"enum\s*\{(.*?)\};", text, re.S)
        self.assertIsNotNone(body, "no enum found in moepcb_ble_peerscan.h")
        uncommented = re.sub(r"/\*.*?\*/", "", body.group(1), flags=re.S)
        names = []
        for match in re.finditer(r"MOEPCB_BLE_SCAN_([A-Z0-9_]+)", uncommented):
            name = match.group(1).lower()
            if name not in names:
                names.append(name)
        return names

    def test_decoder_fields_match_the_firmware_enum(self):
        self.assertEqual(self._enum_names(), diag.PEER_SCAN_FIELDS)

    def test_decoder_field_count_matches_the_header_count(self):
        text = self._header_text()
        match = re.search(r"#define\s+MOEPCB_BLE_PEERSCAN_DIAG_COUNT\s+(\d+)U",
                          text)
        self.assertIsNotNone(match, "no DIAG_COUNT define in the header")
        self.assertEqual(int(match.group(1)), len(diag.PEER_SCAN_FIELDS))

    def test_firmware_readout_lists_fifteen_words(self):
        # The vendor command copies 15 words; the header count is the contract,
        # and 1 + 4 * 15 = 61 bytes still fits the 64-byte v1 response.
        self.assertEqual(len(diag.PEER_SCAN_FIELDS), 15)

    def test_not_attempted_sentinel_matches_the_header(self):
        expected = "#define MOEPCB_BLE_SCAN_NOT_ATTEMPTED 0x{:08X}UL".format(
            diag.PEER_SCAN_NOT_ATTEMPTED)
        self.assertIn(expected, self._header_text())

    def test_no_tmos_task_sentinel_matches_the_header(self):
        expected = "#define MOEPCB_BLE_SCAN_NO_TMOS_TASK 0x{:08X}UL".format(
            diag.PEER_SCAN_QUEUE_NO_TASK)
        self.assertIn(expected, self._header_text())


if __name__ == "__main__":
    unittest.main()
