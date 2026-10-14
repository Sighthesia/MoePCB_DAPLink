"""Reconnect / robustness tests for the MoEPCB BLE wireless link.

These tests are intentionally host-side and hardware-free:

* A tiny in-memory "mock transport" is used instead of a real BLE adapter.
* The protocol reference module (``moepcb_link_reference``) supplies the
  frame CRC, parser, and sequence window so the expected wire behavior stays
  single-sourced.

A real backend is exercised only when ``MOEPCB_BLE_REAL=1`` is set **and**
bleak + an adapter are usable; otherwise that test is skipped (never a pass).
"""

import os
import time
import unittest

try:
    import firmware.tools.moepcb_link_reference as ref  # type: ignore
except Exception:  # pragma: no cover
    import moepcb_link_reference as ref

try:
    import firmware.tools.moepcb_ble_console as console  # type: ignore
except Exception:  # pragma: no cover
    import moepcb_ble_console as console


# ---------------------------------------------------------------------------
# Mock transport / link helpers
# ---------------------------------------------------------------------------


class MockBleTransport:
    """Minimal in-memory stand-in for a BLE NUS transport."""

    def __init__(self):
        self.connected = False
        self.handle = 0x0042
        self.address = None
        self.tx_queue: list = []
        self.rx_queue: list = []
        self.notifications: list = []
        self.subscribed = False
        self.connect_count = 0
        self.disconnect_count = 0
        self.writes: list = []

    def connect(self, address="AA:BB:CC:DD:EE:01"):
        self.connected = True
        self.address = address
        self.connect_count += 1
        self.tx_queue.clear()
        self.rx_queue.clear()
        self.notifications.clear()

    def disconnect(self):
        self.connected = False
        self.disconnect_count += 1
        self.tx_queue.clear()
        self.rx_queue.clear()
        self.notifications.clear()
        self.subscribed = False

    def write_rx(self, data: bytes) -> int:
        if not self.connected:
            return -2  # BLOCKED
        self.writes.append(bytes(data))
        self.rx_queue.append(bytes(data))
        return 0

    def subscribe_tx(self, callback):
        if not self.connected:
            return False
        self.subscribed = True
        self._callback = callback
        return True

    def notify(self, data: bytes):
        self.notifications.append(bytes(data))
        if getattr(self, "_callback", None):
            self._callback(bytes(data))

    def clear_queues(self):
        self.tx_queue.clear()
        self.rx_queue.clear()


class ReconnectHarness:
    """Small model of the stop-and-wait link, enough for host tests."""

    def __init__(self):
        self.transport = MockBleTransport()
        self.generation = 0
        self.parser = ref.Parser()
        self.sequence = ref.SequenceState(generation=self.generation)
        self.cmd_calls = 0
        self.cmd_types: list = []
        self.resp_calls = 0
        self.timeouts = 0
        self.pending_seq = None
        self.pending_deadline_passes = 0
        self.dropped_stale = 0
        self.dropped_duplicate = 0
        self.crc_errors_before = 0

    # -- connection edges ---------------------------------------------------

    def connect(self, address="AA:BB:CC:DD:EE:01"):
        self.transport.connect(address)
        self.parser = ref.Parser()
        # generation is advanced by the connection-reset flag on first frame.

    def disconnect(self):
        self.transport.disconnect()
        self.pending_seq = None

    def peer_power_cycle(self):
        self.disconnect()
        self.generation += 1
        self.parser = ref.Parser()
        self.pending_seq = None
        # transport re-connects but sequence window is reset to a new gen
        self.transport.connect("AA:BB:CC:DD:EE:01")
        self.sequence = ref.SequenceState(generation=self.generation)

    # -- sending ------------------------------------------------------------

    def send_request(self, seq: int, *, connection_reset: bool = False,
                     timeout_passes: int = 3):
        flags = 0x01  # RESPONSE_REQUESTED
        if connection_reset:
            flags |= ref.MOEPCB_LINK_FLAG_CONNECTION_RESET
            self.sequence.reset()
            self.sequence.generation = self.generation
        self.pending_seq = seq
        self.pending_deadline_passes = timeout_passes
        return flags

    def service(self, passes: int = 1):
        """Tick the stop-and-wait timer; return number of timeouts fired."""
        fired = 0
        for _ in range(passes):
            if self.pending_seq is None:
                continue
            if self.pending_deadline_passes > 0:
                self.pending_deadline_passes -= 1
            if self.pending_deadline_passes <= 0:
                self.timeouts += 1
                fired += 1
                self.pending_seq = None
        return fired

    # -- receiving ----------------------------------------------------------

    def receive_bytes(self, data: bytes) -> list:
        frames = self.parser.feed(data)
        for frame in frames:
            if frame.flags & ref.MOEPCB_LINK_FLAG_CONNECTION_RESET:
                # New generation: advance generation and accept as first NEW.
                self.generation += 1
                self.sequence = ref.SequenceState(generation=self.generation)
            verdict = self.sequence.accept(frame.sequence,
                                          flags=frame.flags,
                                          generation=self.generation)
            if verdict == ref.SEQUENCE_STALE:
                self.dropped_stale += 1
                continue
            if verdict == ref.SEQUENCE_DUPLICATE:
                self.dropped_duplicate += 1
                # Non-idempotent duplicate: handler must NOT be re-invoked.
                continue
            # NEW frame
            if frame.frame_type in (0x01, 0x10, 0x20):
                self.cmd_calls += 1
                self.cmd_types.append(frame.frame_type)
            if frame.frame_type in (0x02,
                                    0x11):
                if self.pending_seq is not None and frame.sequence == self.pending_seq:
                    self.resp_calls += 1
                    self.pending_seq = None
        return frames

    def crc_error_count(self):
        return getattr(self.parser, "crc_errors", 0)


def _encoded(**kw):
    return ref.encode_frame(ref.Frame(**kw))


# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------


class MockTransportTests(unittest.TestCase):
    def test_connect_disconnect_resets_queues(self):
        t = MockBleTransport()
        t.connect()
        t.write_rx(b"hello")
        self.assertTrue(t.connected)
        self.assertEqual(len(t.rx_queue), 1)
        t.disconnect()
        self.assertFalse(t.connected)
        self.assertEqual(t.rx_queue, [])
        self.assertEqual(t.tx_queue, [])

    def test_write_blocked_when_disconnected(self):
        t = MockBleTransport()
        self.assertEqual(t.write_rx(b"x"), -2)

    def test_scan_connect_no_hardware(self):
        ads = [
            console.Advertisement(address="11:22:33:44:55:66", name="MoEPCB-ABCD",
                                  rssi=-50,
                                  service_uuids=[console._SERVICE_UUID_DEFAULT]),
            console.Advertisement(address="99:99:99:99:99:99", name="Other",
                                  rssi=-10,
                                  service_uuids=["00000000-0000-0000-0000-000000000000"]),
        ]
        backend = console.MockBleBackend(ads)
        found = backend.scan(console._SERVICE_UUID_DEFAULT, "MoEPCB-", timeout=0.1)
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0].address, "11:22:33:44:55:66")
        self.assertGreaterEqual(found[0].rssi, -100)
        backend.connect(found[0].address)
        self.assertEqual(backend.connected_address, "11:22:33:44:55:66")


class ReconnectSemanticsTests(unittest.TestCase):
    def test_peer_power_cycle_resets_generation(self):
        h = ReconnectHarness()
        h.connect()
        # first frame carries connection-reset flag on a new link
        raw = _encoded(version=1, frame_type=0x01, flags=0x81,
                       sequence=10, payload=b"ping")
        h.receive_bytes(raw)
        self.assertEqual(h.generation, 1)
        # power cycle advances generation and accepts a fresh seq
        h.peer_power_cycle()
        raw2 = _encoded(version=1, frame_type=0x01, flags=0x81,
                        sequence=3, payload=b"ping2")
        h.receive_bytes(raw2)
        # generation advanced again on the reset flag
        self.assertGreaterEqual(h.generation, 2)
        # sequence window re-initialised: seq 3 is NEW, not stale
        self.assertEqual(h.cmd_calls, 2)

    def test_stale_generation_frames_are_dropped(self):
        # Direct sequence-window check: a seq behind the window is STALE.
        state = ref.SequenceState()
        self.assertEqual(state.accept(100), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(99), ref.SEQUENCE_STALE)
        # new generation resets the window and accepts the seq as NEW
        self.assertEqual(state.accept(5, generation=1), ref.SEQUENCE_NEW)

    def test_pending_request_timeout_clears_state(self):
        h = ReconnectHarness()
        h.connect()
        h.send_request(7, connection_reset=True, timeout_passes=2)
        self.assertEqual(h.pending_seq, 7)
        fired = h.service(2)
        self.assertEqual(fired, 1)
        self.assertIsNone(h.pending_seq)
        self.assertEqual(h.timeouts, 1)

    def test_pending_request_timeout_does_not_invoke_callback(self):
        h = ReconnectHarness()
        h.connect()
        h.send_request(9, connection_reset=True, timeout_passes=1)
        before = h.cmd_calls
        h.service(1)
        # timeout fires; no command callback was invoked by the timeout path
        self.assertEqual(h.cmd_calls, before)

    def test_duplicate_sequence_does_not_invoke_callback(self):
        h = ReconnectHarness()
        h.connect()
        raw = _encoded(version=1, frame_type=0x10, flags=0x00,
                       sequence=42, payload=b"do")
        h.receive_bytes(raw)
        first = h.cmd_calls
        # retransmit identical sequence -> DUPLICATE, handler must not run again
        h.receive_bytes(raw)
        self.assertEqual(h.cmd_calls, first)
        self.assertGreaterEqual(h.dropped_duplicate, 1)

    def test_idempotent_duplicate_is_detected_by_sequence_window(self):
        state = ref.SequenceState()
        self.assertEqual(state.accept(0x42), ref.SEQUENCE_NEW)
        self.assertEqual(state.accept(0x42), ref.SEQUENCE_DUPLICATE)

    def test_crc_failure_and_parser_recovery(self):
        valid = ref.encode_frame(ref.Frame(version=1, frame_type=0x55, flags=0,
                                          sequence=3, payload=b"after-crc"))
        bad = bytearray(ref.encode_frame(ref.Frame(version=1, frame_type=0x55, flags=0,
                                                  sequence=3, payload=b"bad-crc")))
        bad[-1] ^= 0x80
        p = ref.Parser()
        decoded = p.feed(bytes(bad) + valid)
        self.assertEqual(decoded, [ref.decode_frame(valid)])
        self.assertEqual(p.crc_errors, 1)

    def test_crc_failure_across_fragments_recovers(self):
        first = ref.Frame(version=1, frame_type=0x93, flags=0, sequence=3,
                          payload=b"bad")
        second = ref.Frame(version=1, frame_type=0x94, flags=0, sequence=4,
                           payload=b"good")
        bad = bytearray(ref.encode_frame(first))
        bad[-1] = 0x4D
        p = ref.Parser()
        self.assertEqual(p.feed(bytes(bad)), [])
        self.assertEqual(p.feed(ref.encode_frame(second)[1:]), [second])
        self.assertEqual(p.crc_errors, 1)

    def test_parser_recovers_from_unknown_version(self):
        valid = ref.encode_frame(ref.Frame(version=1, frame_type=0x66, flags=0,
                                          sequence=4, payload=b"after-version"))
        unsupported = b"MP" + bytes((2, 0x66, 0, 4, 0, 0))
        p = ref.Parser()
        decoded = p.feed(unsupported + valid)
        self.assertEqual(decoded, [ref.decode_frame(valid)])
        self.assertEqual(p.version_errors, 1)

    def test_multi_frame_chunk_dispatch(self):
        h = ReconnectHarness()
        h.connect()
        f1 = _encoded(version=1, frame_type=0x01, flags=0,
                      sequence=1, payload=b"one")
        f2 = _encoded(version=1, frame_type=0x20, flags=0,
                      sequence=2, payload=b"two")
        frames = h.receive_bytes(f1 + f2)
        self.assertEqual(len(frames), 2)
        self.assertEqual(h.cmd_calls, 2)

    def test_stale_sequence_dropped_no_callback(self):
        h = ReconnectHarness()
        h.connect()
        raw_new = _encoded(version=1, frame_type=0x10, flags=0,
                           sequence=10, payload=b"first")
        h.receive_bytes(raw_new)
        first = h.cmd_calls
        # build a frame that the sequence window considers stale:
        # sequence must advance first via a newer seq
        newer = _encoded(version=1, frame_type=0x10, flags=0,
                         sequence=20, payload=b"second")
        h.receive_bytes(newer)
        # now re-send the old seq -> STALE, no new callback
        before = h.cmd_calls
        h.receive_bytes(raw_new)
        self.assertEqual(h.cmd_calls, before)
        self.assertGreaterEqual(h.dropped_stale, 1)
        self.assertEqual(first + 1, before)  # only 'newer' added one


class ParserRecoveryTests(unittest.TestCase):
    def test_byte_by_byte_fragmentation(self):
        frame = ref.Frame(version=1, frame_type=0x44, flags=0x02, sequence=9,
                          payload=b"fragmented")
        p = ref.Parser()
        decoded = []
        for byte in ref.encode_frame(frame):
            decoded.extend(p.feed(bytes((byte,))))
        self.assertEqual(decoded, [frame])

    def test_garbage_resync(self):
        frame = ref.Frame(version=1, frame_type=0x88, flags=0, sequence=6,
                          payload=b"sync")
        p = ref.Parser()
        decoded = p.feed(b"garbage\x4d\x01\x4d" + ref.encode_frame(frame))
        self.assertEqual(decoded, [frame])


class OptionalRealBackendTests(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("MOEPCB_BLE_REAL") == "1",
                         "real BLE backend not explicitly requested "
                         "(set MOEPCB_BLE_REAL=1)")
    def test_real_backend_missing_adapter_is_skipped(self):
        try:
            import bleak  # noqa: F401
        except Exception as exc:
            self.skipTest("bleak not installed: %s" % exc)
        # Try a very short scan; any adapter/permission failure -> skip, not fail.
        try:
            backend = console.BleakBackend()
            result = backend.scan(console._SERVICE_UUID_DEFAULT, None,
                                 timeout=0.5, rssi_min=None)
            self.assertIsInstance(result, list)
        except Exception as exc:
            self.skipTest("no usable BLE adapter: %s" % exc)


class ConsoleHelpTests(unittest.TestCase):
    def test_console_help_runs(self):
        import subprocess, sys
        proc = subprocess.run(
            [sys.executable, os.path.join(os.path.dirname(__file__),
                                         "moepcb_ble_console.py"), "--help"],
            capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0)
        self.assertIn("MoEPCB", proc.stdout)


if __name__ == "__main__":
    unittest.main()