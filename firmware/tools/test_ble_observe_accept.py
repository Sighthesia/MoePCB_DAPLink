"""Host-side tests for the peer-scan co-existence acceptance verdicts.

The harness (`ble_observe_accept.py`) is useless if a bad hardware run can
still print PASS, so every check is exercised here on synthetic samples: one
good sample must pass all checks, and each single defect must turn exactly its
own check red.  A drift gate then pins the harness's command ids and frame
types to the firmware sources, because a renamed/reused vendor sub-command
would make the harness read the wrong payload while still printing a table.
No hardware, no ``bleak``.
"""

import argparse
import asyncio
import contextlib
import io
import os
import re
import sys
import unittest
from unittest import mock

from firmware.tools import ble_diag_read as diag
from firmware.tools import ble_observe_accept as accept

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
VENDOR_SOURCE = os.path.join(REPO_ROOT, "firmware", "cmsis_dap",
                             "DAP_vendor.c")
LINK_HEADER = os.path.join(REPO_ROOT, "firmware", "dap",
                           "moepcb_wireless_link.h")


def words(**overrides):
    value = [0] * 15
    for key, item in overrides.items():
        value[getattr(accept, key)] = item
    return value


def good_sample(**overrides):
    """A sample where every measured check passes.

    ``scan_status``, if given, is written into all three scan snapshots. The
    firmware latches the four role status words once and never rewrites them,
    so a defect has to be present in every snapshot - a later snapshot still
    claiming SUCCESS would just contradict it.
    """
    status = overrides.pop("scan_status", {})
    sample = accept.Sample(
        stage=accept.STAGE_STARTED,
        scan_before=words(SCAN_DEVICE_INFO_EVENTS=0, **status),
        scan_idle=words(SCAN_DEVICE_INFO_EVENTS=17, **status),
        scan_link=words(SCAN_DEVICE_INFO_EVENTS=23, **status),
        link_before=[0] * 15,
        link_after=words(LINK_RX_FRAMES=1, LINK_TX_FRAMES=1),
        scan_matched=True,
        scan_name="MoEPCB-4EE0",
        scan_rssi=-54,
        scan_seen=102,
        sent_payload=b"hello",
        pong=b"hello",
    )
    for key, item in overrides.items():
        setattr(sample, key, item)
    return sample


def verdict(checks, name):
    for check in checks:
        if check.name == name:
            return check
    raise AssertionError(f"no check named {name}")


class GoodRunTests(unittest.TestCase):
    def test_good_sample_passes_every_check(self):
        checks = accept.evaluate(good_sample())

        self.assertEqual([c.name for c in checks],
                         ["role_started", "peerscan_accepted", "advertising",
                          "peerscan_rx", "nus_link", "scan_during_link",
                          "link_counters"])
        self.assertTrue(all(c.ok is True for c in checks),
                        [(c.name, c.ok, c.detail) for c in checks])

    def test_mock_backend_self_check_exits_zero(self):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = accept.main(["--backend", "mock"])
        self.assertEqual(code, 0)
        self.assertIn("verdict: PASS (all 7 checks)", buffer.getvalue())


class SingleDefectTests(unittest.TestCase):
    """One broken observation must fail exactly one check."""

    def assert_only_fails(self, name, sample):
        checks = accept.evaluate(sample)
        failed = [c.name for c in checks if c.ok is False]
        self.assertEqual(failed, [name],
                         [(c.name, c.ok, c.detail) for c in checks])

    def test_second_role_rejected(self):
        sample = good_sample(scan_status={"SCAN_INIT_STATUS": 0x11})
        self.assert_only_fails("peerscan_accepted", sample)
        detail = verdict(accept.evaluate(sample),
                         "peerscan_accepted").detail
        self.assertIn("bleAlreadyInRequestedMode", detail)

    def test_second_role_without_a_tmos_task(self):
        sample = good_sample(
            scan_status={"SCAN_QUEUE_STATUS": accept.PEER_SCAN_QUEUE_NO_TASK})
        self.assert_only_fails("peerscan_accepted", sample)

    def test_discovery_never_started(self):
        sample = good_sample(
            scan_status={"SCAN_DISC_START_STATUS": 0x12})
        self.assert_only_fails("peerscan_accepted", sample)

    def test_a_late_role_start_still_passes(self):
        # The scan is started from a queued TMOS event and its discovery opens
        # asynchronously, so a healthy image's very first snapshot can still
        # read "not attempted". Only the latest snapshot may be judged.
        sample = good_sample()
        sample.scan_before = words(
            SCAN_DEVICE_INFO_EVENTS=0,
            SCAN_DEVICE_START_STATUS=accept.PEER_SCAN_NOT_ATTEMPTED,
            SCAN_DISC_START_STATUS=accept.PEER_SCAN_NOT_ATTEMPTED)
        # A healthy later snapshot, as the real firmware would have written it.
        sample.scan_link = words(SCAN_DEVICE_INFO_EVENTS=23)

        self.assertIs(verdict(accept.evaluate(sample),
                              "peerscan_accepted").ok, True)

    def test_a_step_never_reached_does_not_read_as_success(self):
        # Same defect as the 2026-10-18 run: the status word was never written
        # but the old firmware left it at 0, which read as SUCCESS.
        sample = good_sample(scan_status={
            "SCAN_DISC_START_STATUS": accept.PEER_SCAN_NOT_ATTEMPTED})
        self.assert_only_fails("peerscan_accepted", sample)
        detail = verdict(accept.evaluate(sample),
                         "peerscan_accepted").detail
        self.assertIn("discovery=not attempted", detail)

    def test_advertising_not_found_by_the_host_scan(self):
        self.assert_only_fails("advertising",
                               good_sample(scan_matched=False))

    def test_scan_received_nothing(self):
        sample = good_sample(scan_idle=words(SCAN_DEVICE_INFO_EVENTS=0))
        self.assert_only_fails("peerscan_rx", sample)

    def test_no_pong_answered(self):
        self.assert_only_fails("nus_link", good_sample(pong=None))

    def test_pong_payload_mismatch(self):
        self.assert_only_fails("nus_link", good_sample(pong=b"HELLO"))

    def test_connect_failure_is_a_link_failure(self):
        sample = good_sample(pong=None,
                             connect_error="connect failed: timeout")
        self.assert_only_fails("nus_link", sample)

    def test_scanning_stopped_when_connected(self):
        sample = good_sample(
            scan_link=words(SCAN_DEVICE_INFO_EVENTS=17))
        self.assert_only_fails("scan_during_link", sample)

    def test_link_never_carried_a_frame(self):
        sample = good_sample(link_after=[0] * 15)
        self.assert_only_fails("link_counters", sample)

    def test_a_dropped_frame_fails_the_counters(self):
        sample = good_sample(link_after=words(LINK_RX_FRAMES=1,
                                              LINK_TX_FRAMES=1,
                                              LINK_TX_DROPPED=1))
        self.assert_only_fails("link_counters", sample)

    def test_transport_drop_fails_the_counters(self):
        after = words(LINK_RX_FRAMES=1, LINK_TX_FRAMES=1)
        after[accept.LINK_TRANSPORT_DROPS[0]] = 1
        self.assert_only_fails("link_counters",
                               good_sample(link_after=after))

    def test_peripheral_never_started_advertising(self):
        self.assert_only_fails("role_started",
                               good_sample(stage=accept.CMD_STAGE))


class MissingTelemetryTests(unittest.TestCase):
    """A missing answer is never a pass.

    An absent 0x16 reply is not "no data to judge": it is the positive
    observation that the running image does not expose the peer scan, so
    the check that asked for it fails.  Checks whose *evidence window* is
    unusable for another reason (no snapshot while connected) stay skipped.
    """

    def test_not_an_observe_image(self):
        sample = good_sample(scan_before=None, scan_idle=None,
                             scan_link=None)
        checks = accept.evaluate(sample)

        self.assertFalse(verdict(checks, "peerscan_accepted").ok)
        self.assertIsNone(verdict(checks, "peerscan_rx").ok)
        self.assertIsNone(verdict(checks, "scan_during_link").ok)

    def test_no_diag_reply_at_all(self):
        sample = accept.Sample()

        checks = accept.evaluate(sample)

        # Nothing answered, so the image under test is not identified at all.
        self.assertFalse(verdict(checks, "role_started").ok)
        self.assertFalse(verdict(checks, "advertising").ok)
        self.assertFalse(verdict(checks, "peerscan_accepted").ok)

    def test_missing_link_counters_is_a_skip(self):
        sample = good_sample(link_before=None, link_after=None)

        self.assertIsNone(verdict(accept.evaluate(sample),
                                  "link_counters").ok)


class EnvironmentTests(unittest.TestCase):
    """An unusable node is "could not run", not a verdict about the device."""

    def test_unreadable_hidraw_node_is_an_environment_error(self):
        with self.assertRaises(accept.EnvError):
            accept._open_hidraw("/dev/definitely-not-a-node")

    def test_a_readable_node_is_accepted(self):
        self.assertEqual(accept._open_hidraw("/dev/null"), "/dev/null")


class DriftGateTests(unittest.TestCase):
    """The harness must read what the firmware actually publishes."""

    @staticmethod
    def _define(path, name):
        with open(path, "r", encoding="utf-8") as handle:
            text = handle.read()
        match = re.search(rf"^\s*#define\s+{name}\s+(0x[0-9A-Fa-f]+)U?",
                          text, re.MULTILINE)
        if match is None:
            raise AssertionError(f"no #define {name} in {path}")
        return int(match.group(1), 16)

    def test_vendor_sub_commands_match_the_firmware_switch(self):
        self.assertEqual(accept.CMD_STAGE,
                         self._define(VENDOR_SOURCE, "BLE_DIAG_STAGE"))
        self.assertEqual(accept.CMD_LINK,
                         self._define(VENDOR_SOURCE, "BLE_DIAG_LINK_STATS"))
        self.assertEqual(accept.CMD_PEER_SCAN,
                         self._define(VENDOR_SOURCE, "BLE_DIAG_PEER_SCAN"))

    def test_the_sub_commands_are_distinct(self):
        self.assertEqual(len({accept.CMD_STAGE, accept.CMD_LINK,
                              accept.CMD_PEER_SCAN}), 3)

    def test_link_frame_types_match_the_protocol_header(self):
        self.assertEqual(accept.TYPE_PING,
                         self._define(LINK_HEADER, "MOEPCB_LINK_TYPE_PING"))
        self.assertEqual(accept.TYPE_PONG,
                         self._define(LINK_HEADER, "MOEPCB_LINK_TYPE_PONG"))

    def test_started_stage_is_the_one_the_decoder_names(self):
        # STAGE_STARTED is derived from diag.STAGES, and
        # test_ble_diag_read.py pins that table to the firmware stage enum;
        # this asserts the derivation picked the accepting stage, not a
        # "START_DEVICE" event name that merely starts with the same word.
        self.assertEqual(accept.STAGE_STARTED, 0x14)
        self.assertTrue(accept.diag.STAGES[0x14].startswith("STARTED"),
                        accept.diag.STAGES[0x14])


class ReportTests(unittest.TestCase):
    def _report(self, sample, checks):
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            code = accept._print_report(sample, checks, "x")
        return code, buffer.getvalue()

    def test_failure_makes_the_verdict_fail(self):
        sample = good_sample(pong=None)
        code, text = self._report(sample, accept.evaluate(sample))
        self.assertEqual(code, 1)
        self.assertIn("verdict: FAIL (1 of 7 measured checks failed)", text)

    def test_all_pass_is_exit_zero(self):
        sample = good_sample()
        code, text = self._report(sample, accept.evaluate(sample))
        self.assertEqual(code, 0)
        self.assertIn("verdict: PASS (all 7 checks)", text)
        self.assertNotIn("FAIL", text)

    def test_the_report_shows_the_last_peer_for_the_byte_order_check(self):
        words_ = observed_words(23, rssi=-54, address=b"\xe0\x4e\x7a\x1c\xf9\x3d")
        sample = good_sample(scan_link=words_)

        _, text = self._report(sample, accept.evaluate(sample))

        self.assertIn("last peer seen by the scanner:", text)
        self.assertIn("last_rssi", text)
        self.assertIn("last_addr_bytes", text)
        self.assertIn("e0 4e 7a 1c f9 3d", text)

    def test_the_report_omits_the_peer_when_there_is_no_snapshot(self):
        sample = accept.Sample()

        _, text = self._report(sample, accept.evaluate(sample))

        self.assertNotIn("last peer seen", text)

    def test_skips_are_reported_as_skips_not_failures(self):
        sample = good_sample(scan_idle=None, scan_link=None)
        code, text = self._report(sample, accept.evaluate(sample))
        self.assertEqual(code, 0)
        self.assertIn("SKIP", text)
        self.assertIn("PASS", text)


# ---------------------------------------------------------------------------
# The hardware path, driven by a fake probe and a fake radio
# ---------------------------------------------------------------------------


def stage_report(stage, flags=1, state=2, detail=0, updates=1):
    """A 0x12 reply, framed the way the vendor command returns it."""
    body = bytes([diag.MAGIC, stage, flags, state])
    body += detail.to_bytes(4, "little", signed=True)
    body += updates.to_bytes(4, "little")
    return (b"\x80" + body).ljust(diag.REPORT_SIZE, b"\x00")


def words_report(magic, words_):
    body = bytes([magic]) + b"".join(w.to_bytes(4, "little") for w in words_)
    return (b"\x80" + body).ljust(diag.REPORT_SIZE, b"\x00")


class FakeProbe:
    """Answers the three vendor commands from per-command queues.

    The queues are the sequence the harness will read, so the test controls
    exactly what each snapshot sees; the last entry repeats if read again.
    """

    def __init__(self, stage=accept.STAGE_STARTED,
                 peerscan=None, link=None, silent=False):
        self.silent = silent
        self.stage = stage
        self.peerscan = list(peerscan or [])
        self.link = list(link or [])
        self.reads = []

    def read_report(self, path, timeout, command=0x12):
        self.reads.append(command)
        if self.silent:
            return None
        if command == accept.CMD_STAGE:
            return stage_report(self.stage)
        if command == accept.CMD_PEER_SCAN:
            return words_report(0x5C, self._next(self.peerscan))
        if command == accept.CMD_LINK:
            return words_report(0x5B, self._next(self.link))
        raise AssertionError(f"unexpected command 0x{command:02X}")

    @staticmethod
    def _next(queue):
        if len(queue) > 1:
            return queue.pop(0)
        return queue[0] if queue else [0] * 15


class FakeAdv:
    def __init__(self, name, rssi, service_uuids):
        self.local_name = name
        self.rssi = rssi
        self.service_uuids = service_uuids


class FakeDevice:
    def __init__(self, name, address):
        self.name = name
        self.address = address


class FakeScanner:
    result = {}

    def __init__(self):
        self.discovered_devices_and_advertisement_data = {}

    async def start(self):
        self.discovered_devices_and_advertisement_data = dict(type(self).result)

    async def stop(self):
        pass


class FakeClient:
    """Records what the harness wrote and lets the test answer it."""

    written = []
    on_write = None

    def __init__(self, address):
        self.address = address
        self.notify = None
        self.connected = False

    async def connect(self):
        self.connected = True

    async def start_notify(self, uuid, callback):
        self.notify = callback

    async def stop_notify(self, uuid):
        pass

    async def write_gatt_char(self, uuid, data, response=False):
        type(self).written.append(bytes(data))
        if type(self).on_write is not None:
            type(self).on_write(bytes(data), self.notify)

    async def disconnect(self):
        self.connected = False


FAKE_BLEAK = type(sys)("bleak")
FAKE_BLEAK.BleakScanner = FakeScanner
FAKE_BLEAK.BleakClient = FakeClient


def harness_args(**overrides):
    values = dict(
        device="/dev/null", timeout=0.01, scan_timeout=0.0,
        observe_wait=0.0, response_timeout=0.05, payload=b"hello",
        flags=0, sequence=0,
        service_uuid=accept.console._SERVICE_UUID_DEFAULT,
        name_prefix=accept.console._NAME_PREFIX_DEFAULT,
        rssi_min=None,
        rx_uuid=accept.console._RX_UUID_DEFAULT,
        tx_uuid=accept.console._TX_UUID_DEFAULT,
    )
    values.update(overrides)
    return argparse.Namespace(**values)


def observed_words(device_info_events, rssi=None, address=None):
    value = [0] * 15
    value[accept.SCAN_DEVICE_INFO_EVENTS] = device_info_events
    if rssi is not None:
        value[accept.diag.PEER_SCAN_FIELDS.index("last_rssi")] = rssi & 0xFF
    if address is not None:
        low = accept.diag.PEER_SCAN_FIELDS.index("last_addr_low")
        value[low] = int.from_bytes(address[:4], "little")
        value[low + 1] = int.from_bytes(address[4:], "little")
    return value


def link_words(rx_frames, tx_frames, **overrides):
    value = [0] * 15
    value[accept.LINK_RX_FRAMES] = rx_frames
    value[accept.LINK_TX_FRAMES] = tx_frames
    for key, item in overrides.items():
        value[getattr(accept, key)] = item
    return value


class HardwareRunnerTests(unittest.TestCase):
    """Drive `_run_hardware` end to end against a fake probe and radio."""

    def setUp(self):
        FakeScanner.result = {}
        FakeClient.written = []
        FakeClient.on_write = None
        # enterContext applies the patch now and undoes it in cleanup; a bare
        # addCleanup(mock.patch.dict, ...) would only construct a patcher at
        # cleanup time and never install the fake.
        self.enterContext(mock.patch.dict(sys.modules, {"bleak": FAKE_BLEAK}))

    def install_probe(self, probe):
        patcher = mock.patch.object(accept.diag, "read_report",
                                    side_effect=probe.read_report)
        patcher.start()
        self.addCleanup(patcher.stop)

    def advertise(self, name="MoEPCB-4EE0", rssi=-54):
        FakeScanner.result = {
            "AA:BB:CC:DD:EE:FF": (
                FakeDevice(name, "AA:BB:CC:DD:EE:FF"),
                FakeAdv(name, rssi, [accept.console._SERVICE_UUID_DEFAULT]),
            )
        }

    def echo_pong(self, payload=None):
        """Answer each PING with a PONG; None echoes the PING's payload."""
        parser = accept.console.LINKREF.Parser()

        def on_write(data, notify):
            for frame in parser.feed(data):
                if frame.frame_type == accept.TYPE_PING:
                    body = (bytes(frame.payload) if payload is None
                            else payload)
                    notify(None, accept.console.encode_frame_from_args(
                        accept.TYPE_PONG, 0, 0, body))

        FakeClient.on_write = on_write

    def run_harness(self, probe, **args):
        self.install_probe(probe)
        return asyncio.run(accept._run_hardware(harness_args(**args)))

    def test_a_good_run_passes_every_check(self):
        self.advertise()
        self.echo_pong()
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17, rssi=-54),
                      observed_words(23, rssi=-54)],
            link=[link_words(0, 0), link_words(1, 1)])

        sample = self.run_harness(probe)
        checks = accept.evaluate(sample)

        self.assertTrue(all(c.ok is True for c in checks),
                        [(c.name, c.ok, c.detail) for c in checks])
        # The PING really went out on the RX characteristic, and the verdict
        # used the payload the firmware echoed back.
        self.assertEqual(len(FakeClient.written), 1)
        sent = accept.console.LINKREF.decode_frame(FakeClient.written[0])
        self.assertEqual(sent.frame_type, accept.TYPE_PING)
        self.assertEqual(sent.payload, b"hello")
        self.assertEqual(sample.pong, b"hello")

    def test_the_probe_is_read_before_between_and_after_the_link(self):
        self.advertise()
        self.echo_pong()
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17),
                      observed_words(23)],
            link=[link_words(0, 0), link_words(1, 1)])

        self.run_harness(probe)

        self.assertEqual(probe.reads, [accept.CMD_STAGE, accept.CMD_PEER_SCAN,
                                       accept.CMD_LINK, accept.CMD_PEER_SCAN,
                                       accept.CMD_PEER_SCAN, accept.CMD_LINK])

    def test_a_probe_that_never_answers_is_reported_as_no_telemetry(self):
        sample = self.run_harness(FakeProbe(silent=True))
        checks = accept.evaluate(sample)

        self.assertFalse(verdict(checks, "role_started").ok)
        self.assertFalse(verdict(checks, "peerscan_accepted").ok)
        self.assertIsNone(verdict(checks, "peerscan_rx").ok)
        self.assertIn("answered none of 0x12/0x15/0x16", sample.notes[0])

    def test_a_probe_that_accepts_only_the_first_role_fails_peerscan(self):
        self.advertise()
        self.echo_pong()

        def rejected(device_info_events):
            value = observed_words(device_info_events)
            value[accept.SCAN_INIT_STATUS] = 0x11  # bleAlreadyInRequestedMode
            return value

        probe = FakeProbe(
            peerscan=[rejected(0), rejected(17), rejected(23)],
            link=[link_words(0, 0), link_words(1, 1)])

        sample = self.run_harness(probe)

        self.assertTrue(verdict(accept.evaluate(sample),
                                "peerscan_accepted").ok is False)

    def test_a_link_that_never_answers_fails_the_nus_check(self):
        self.advertise()          # no echo_pong: the peer is silent
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17),
                      observed_words(23)],
            link=[link_words(0, 0), link_words(1, 0)])

        sample = self.run_harness(probe)

        self.assertIsNone(sample.pong)
        self.assertEqual(len(FakeClient.written), 1)   # the PING did go out
        self.assertIs(verdict(accept.evaluate(sample), "nus_link").ok, False)

    def test_an_echo_with_the_wrong_payload_fails_the_nus_check(self):
        self.advertise()
        self.echo_pong(payload=b"HELLO")

        sample = self.run_harness(FakeProbe(
            peerscan=[observed_words(0), observed_words(17),
                      observed_words(23)],
            link=[link_words(0, 0), link_words(1, 1)]))

        self.assertEqual(sample.pong, b"HELLO")
        self.assertIs(verdict(accept.evaluate(sample), "nus_link").ok, False)

    def test_a_board_that_is_not_on_the_air_fails_advertising(self):
        # Nothing advertises: no scan match, so the link phase never runs.
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(0)],
            link=[link_words(0, 0), link_words(0, 0)])

        sample = self.run_harness(probe)
        checks = accept.evaluate(sample)

        self.assertIs(verdict(checks, "advertising").ok, False)
        self.assertIs(verdict(checks, "peerscan_rx").ok, False)
        self.assertEqual(FakeClient.written, [])

    def test_scanning_that_stops_at_connect_fails_the_coexistence_check(self):
        self.advertise()
        self.echo_pong()
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17),
                      observed_words(17)],
            link=[link_words(0, 0), link_words(1, 1)])

        sample = self.run_harness(probe)

        # Not a skip: the link really ran and the counter really stood still.
        self.assertIs(verdict(accept.evaluate(sample),
                              "scan_during_link").ok, False)
        self.assertEqual(len(FakeClient.written), 1)

    def test_a_connect_failure_is_reported_with_its_cause(self):
        self.advertise()
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17)],
            link=[link_words(0, 0), link_words(0, 0)])

        async def refuse(self_):
            raise RuntimeError("peer refused the connection")

        with mock.patch.object(FakeClient, "connect", refuse):
            sample = self.run_harness(probe)

        self.assertIn("peer refused the connection", sample.connect_error)
        self.assertIs(verdict(accept.evaluate(sample), "nus_link").ok, False)

    def test_dropped_counters_fail_the_counter_check(self):
        self.advertise()
        self.echo_pong()
        probe = FakeProbe(
            peerscan=[observed_words(0), observed_words(17),
                      observed_words(23)],
            link=[link_words(0, 0), link_words(1, 1, LINK_TX_DROPPED=1)])

        sample = self.run_harness(probe)

        self.assertIs(verdict(accept.evaluate(sample),
                              "link_counters").ok, False)

    def test_a_missing_bleak_installation_is_an_environment_error(self):
        with mock.patch.dict(sys.modules, {"bleak": None}):
            with self.assertRaises(accept.EnvError):
                asyncio.run(accept._run_hardware(harness_args()))


if __name__ == "__main__":
    unittest.main()
