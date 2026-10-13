"""Behavioral tests for the standalone MoEPCB wireless frame protocol."""

import unittest

from firmware.tools import moepcb_link_reference as ref


class FrameProtocolTests(unittest.TestCase):
    def test_crc16_ccitt_false_known_vector(self):
        self.assertEqual(ref.crc16_ccitt_false(b"123456789"), 0x29B1)

    def test_encode_uses_exact_sof_little_endian_length_and_crc(self):
        frame = ref.Frame(version=1, frame_type=0x10, flags=0x01,
                          sequence=0x7F, payload=b"AB")

        encoded = ref.encode_frame(frame)

        self.assertEqual(encoded[:2], b"MP")
        self.assertEqual(encoded[2:8], bytes((1, 0x10, 0x01, 0x7F, 2, 0)))
        self.assertEqual(encoded[8:10], b"AB")
        expected_crc = ref.crc16_ccitt_false(encoded[2:10])
        self.assertEqual(int.from_bytes(encoded[10:12], "little"), expected_crc)
        self.assertEqual(len(encoded), 12)

    def test_zero_length_payload_round_trips(self):
        frame = ref.Frame(version=1, frame_type=0x22, flags=0,
                          sequence=4, payload=b"")

        encoded = ref.encode_frame(frame)
        decoded = ref.decode_frame(encoded)

        self.assertEqual(decoded, frame)
        self.assertEqual(len(encoded), 10)

    def test_maximum_payload_round_trips_without_truncation(self):
        payload = bytes(range(192))
        frame = ref.Frame(version=1, frame_type=0x33, flags=0x04,
                          sequence=0xFE, payload=payload)

        encoded = ref.encode_frame(frame)
        decoded = ref.decode_frame(encoded)

        self.assertEqual(len(encoded), 202)
        self.assertEqual(decoded.payload, payload)

    def test_payload_above_limit_is_rejected(self):
        frame = ref.Frame(version=1, frame_type=1, flags=0,
                          sequence=0, payload=b"x" * 193)

        with self.assertRaises(ValueError):
            ref.encode_frame(frame)

    def test_parser_handles_byte_by_byte_fragmentation(self):
        frame = ref.Frame(version=1, frame_type=0x44, flags=0x02,
                          sequence=9, payload=b"fragmented")
        parser = ref.Parser()
        decoded = []

        for byte in ref.encode_frame(frame):
            decoded.extend(parser.feed(bytes((byte,))))

        self.assertEqual(decoded, [frame])

    def test_parser_handles_arbitrary_fragments_and_multiple_frames(self):
        frames = [
            ref.Frame(version=1, frame_type=0x01, flags=0,
                      sequence=1, payload=b"one"),
            ref.Frame(version=1, frame_type=0x02, flags=0x01,
                      sequence=2, payload=b"two" * 17),
        ]
        stream = b"\x00\xFF" + b"".join(ref.encode_frame(frame) for frame in frames)
        parser = ref.Parser()
        decoded = []
        cursor = 0
        for width in (3, 1, 8, 2, 13, 5, 21, 34):
            if cursor >= len(stream):
                break
            decoded.extend(parser.feed(stream[cursor:cursor + width]))
            cursor += width
        decoded.extend(parser.feed(stream[cursor:]))

        self.assertEqual(decoded, frames)

    def test_malformed_length_is_rejected_and_parser_resynchronizes(self):
        valid = ref.encode_frame(
            ref.Frame(version=1, frame_type=0x55, flags=0,
                      sequence=3, payload=b"after-length"))
        malformed = b"MP" + bytes((1, 0x55, 0, 3, 193, 0))
        parser = ref.Parser()

        decoded = parser.feed(malformed + valid)

        self.assertEqual(decoded, [ref.decode_frame(valid)])
        self.assertEqual(parser.length_errors, 1)

    def test_unsupported_version_is_rejected_and_parser_resynchronizes(self):
        valid = ref.encode_frame(
            ref.Frame(version=1, frame_type=0x66, flags=0,
                      sequence=4, payload=b"after-version"))
        unsupported = b"MP" + bytes((2, 0x66, 0, 4, 0, 0))
        parser = ref.Parser()

        decoded = parser.feed(unsupported + valid)

        self.assertEqual(decoded, [ref.decode_frame(valid)])
        self.assertEqual(parser.version_errors, 1)

    def test_invalid_version_preserves_trailing_sof_across_fragments(self):
        frame = ref.Frame(version=1, frame_type=0x56, flags=0,
                          sequence=8, payload=b"after-trailing-sof")
        encoded = ref.encode_frame(frame)
        parser = ref.Parser()

        self.assertEqual(parser.feed(b"MP\x4D"), [])
        self.assertEqual(parser.feed(encoded[1:]), [frame])
        self.assertEqual(parser.version_errors, 1)

    def test_crc_failure_is_rejected_and_parser_resynchronizes(self):
        valid = ref.encode_frame(
            ref.Frame(version=1, frame_type=0x77, flags=0,
                      sequence=5, payload=b"after-crc"))
        bad_crc = bytearray(ref.encode_frame(
            ref.Frame(version=1, frame_type=0x77, flags=0,
                      sequence=5, payload=b"bad-crc")))
        bad_crc[-1] ^= 0x80
        parser = ref.Parser()

        decoded = parser.feed(bytes(bad_crc) + valid)

        self.assertEqual(decoded, [ref.decode_frame(valid)])
        self.assertEqual(parser.crc_errors, 1)

    def test_crc_failure_scans_candidate_for_next_sof(self):
        embedded = [
            ref.Frame(version=1, frame_type=0x91, flags=0,
                      sequence=1, payload=b"first"),
            ref.Frame(version=1, frame_type=0x92, flags=0,
                      sequence=2, payload=b"second"),
        ]
        payload = ref.encode_frame(embedded[0]) + ref.encode_frame(embedded[1])
        payload += b"\xAA" * (ref.MOEPCB_LINK_MAX_PAYLOAD - len(payload))
        bad = bytearray(ref.encode_frame(
            ref.Frame(version=1, frame_type=0x90, flags=0,
                      sequence=0, payload=payload)))
        bad[-1] ^= 0x01
        parser = ref.Parser()

        decoded = parser.feed(bytes(bad))

        self.assertEqual(decoded, embedded)
        self.assertEqual(parser.crc_errors, 1)

    def test_crc_failure_preserves_trailing_sof_across_fragments(self):
        first = ref.Frame(version=1, frame_type=0x93, flags=0,
                          sequence=3, payload=b"bad")
        second = ref.Frame(version=1, frame_type=0x94, flags=0,
                           sequence=4, payload=b"good")
        bad = bytearray(ref.encode_frame(first))
        bad[-1] = 0x4D
        parser = ref.Parser()

        self.assertEqual(parser.feed(bytes(bad)), [])
        self.assertEqual(parser.feed(ref.encode_frame(second)[1:]), [second])
        self.assertEqual(parser.crc_errors, 1)

    def test_garbage_and_partial_sof_resynchronize(self):
        frame = ref.Frame(version=1, frame_type=0x88, flags=0,
                          sequence=6, payload=b"sync")
        parser = ref.Parser()

        decoded = parser.feed(b"garbage\x4D\x01\x4D" + ref.encode_frame(frame))

        self.assertEqual(decoded, [frame])


class SequenceTests(unittest.TestCase):
    def test_new_duplicate_stale_and_wraparound(self):
        state = ref.SequenceState()

        self.assertEqual(state.accept(0xFE), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0xFE), ref.SEQUENCE_DUPLICATE)
        self.assertEqual(state.accept(0xFD), ref.SEQUENCE_STALE)
        self.assertEqual(state.accept(0xFF), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x00), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x7F), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x80), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x01), ref.SEQUENCE_STALE)

    def test_exact_half_range_is_stale(self):
        state = ref.SequenceState()

        self.assertEqual(state.accept(0x00), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x80), ref.SEQUENCE_STALE)

    def test_connection_reset_flag_contract(self):
        state = ref.SequenceState(generation=10)

        self.assertEqual(state.accept(100), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(7, flags=ref.SEQUENCE_CONNECTION_RESET),
                         ref.SEQUENCE_NEW)
        self.assertEqual(state.generation, 11)
        self.assertEqual(state.accept(7, flags=ref.SEQUENCE_CONNECTION_RESET),
                         ref.SEQUENCE_DUPLICATE)
        self.assertEqual(state.generation, 11)
        self.assertEqual(state.accept(7), ref.SEQUENCE_DUPLICATE)

        state.reset()
        self.assertEqual(state.generation, 12)
        self.assertEqual(state.accept(3), ref.SEQUENCE_NEW)

    def test_connection_generation_resets_sequence_window(self):
        state = ref.SequenceState(generation=10)

        self.assertEqual(state.accept(100), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(10, generation=11), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(10), ref.SEQUENCE_DUPLICATE)
        self.assertEqual(state.accept(9), ref.SEQUENCE_STALE)


if __name__ == "__main__":
    unittest.main()
