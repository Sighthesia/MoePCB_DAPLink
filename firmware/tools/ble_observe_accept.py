#!/usr/bin/env python3
"""One-command acceptance for the peer-scan co-existence image.

The question (`firmware/tools/BLE_WIRELESS.md`, "Task 9"): can one firmware be
a Peripheral (advertise, serve NUS, hold one link) and a Central-role
scan (receive peer advertisements) at the same time?  This drives the whole evidence chain
and prints a PASS/FAIL table; every number it judged is printed, so a verdict
can be re-read from the same output instead of re-run.

    python3 firmware/tools/ble_observe_accept.py --backend mock   # self-check
    python3 firmware/tools/ble_observe_accept.py                   # hardware
    python3 firmware/tools/ble_observe_accept.py --json

Design notes:

* The verdict layer (`evaluate()`) is pure: it takes a `Sample` of raw
  observations and returns checks.  `--backend mock` and
  `firmware/tools/test_ble_observe_accept.py` exercise that same layer on
  synthetic samples, so the harness itself is testable with no radio.
* `bleak` is imported lazily inside the hardware runner.  A missing module or
  a missing adapter is an error exit (2), never a silent pass.
* After the run, `ble_diag_read.py --observe` / `--link` on the same board
  must reproduce the numbers printed here; nothing is smoothed or averaged.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import sys
import time
from dataclasses import dataclass, field, asdict
from typing import List, Optional

try:
    from firmware.tools import ble_diag_read as diag
except Exception:  # pragma: no cover - direct script execution
    import ble_diag_read as diag

try:
    from firmware.tools import moepcb_ble_console as console
except Exception:  # pragma: no cover - direct script execution
    import moepcb_ble_console as console


# Stages, counter names and status names are single-sourced from the firmware
# headers through ble_diag_read's tables, not re-typed here: the drift gates in
# test_ble_diag_read.py already pin those tables to firmware/dap/*.h, so this
# harness inherits the same guarantee.  Only the vendor command ids (which come
# from the DAP_vendor.c sub-command switch) and the link frame types (from
# moepcb_wireless_link.h) are written out.
CMD_STAGE = 0x12
CMD_LINK = 0x15
CMD_PEER_SCAN = 0x16

STAGE_STARTED = next(stage for stage, label in diag.STAGES.items()
                     if label.startswith("STARTED"))

_LINK = {name: index for index, name in enumerate(diag.LINK_COUNTERS)}
LINK_RX_FRAMES = _LINK["rx_frames"]
LINK_RX_DROPPED = _LINK["rx_dropped"]
LINK_TX_FRAMES = _LINK["tx_frames"]
LINK_TX_DROPPED = _LINK["tx_dropped"]
# Every counter the transport layer itself bumped; any of them is a loss the
# protocol did not ask for.
LINK_TRANSPORT_DROPS = tuple(index for index, name
                             in enumerate(diag.LINK_COUNTERS)
                             if name.startswith("transport_"))

_SCAN_INDEX = {name: index for index, name in enumerate(diag.PEER_SCAN_FIELDS)}
SCAN_INIT_STATUS = _SCAN_INDEX["init_status"]
SCAN_DEVICE_START_STATUS = _SCAN_INDEX["device_start_status"]
SCAN_QUEUE_STATUS = _SCAN_INDEX["queue_status"]
SCAN_DISC_START_STATUS = _SCAN_INDEX["disc_start_status"]
SCAN_DEVICE_INFO_EVENTS = _SCAN_INDEX["device_info_events"]

PEER_SCAN_QUEUE_NO_TASK = diag.PEER_SCAN_QUEUE_NO_TASK
PEER_SCAN_NOT_ATTEMPTED = diag.PEER_SCAN_NOT_ATTEMPTED

TYPE_PING = 0x01
TYPE_PONG = 0x02


class EnvError(RuntimeError):
    """The run could not be attempted (no adapter, no hidraw node, ...)."""


@dataclass
class Sample:
    """Raw observations; the only input to `evaluate()`."""

    stage: Optional[int] = None
    scan_before: Optional[List[int]] = None
    scan_idle: Optional[List[int]] = None
    scan_link: Optional[List[int]] = None
    link_before: Optional[List[int]] = None
    link_after: Optional[List[int]] = None
    scan_matched: bool = False
    scan_name: Optional[str] = None
    scan_rssi: Optional[int] = None
    scan_seen: Optional[int] = None
    sent_payload: bytes = b""
    pong: Optional[bytes] = None
    connect_error: Optional[str] = None
    notes: List[str] = field(default_factory=list)

    def to_json(self) -> dict:
        data = asdict(self)
        data["sent_payload"] = self.sent_payload.hex()
        data["pong"] = None if self.pong is None else self.pong.hex()
        return data


@dataclass
class Check:
    name: str
    ok: Optional[bool]          # None = not measured (a skip, never a pass)
    detail: str


def _fmt_events(words: Optional[List[int]]) -> str:
    if words is None:
        return "?"
    return str(words[SCAN_DEVICE_INFO_EVENTS])


def _fmt_stage(stage: Optional[int]) -> str:
    if stage is None:
        return "?"
    label = diag.STAGES.get(stage, "UNKNOWN").split()[0]
    return f"0x{stage:02X} {label}"


def evaluate(sample: Sample) -> List[Check]:
    """Turn raw observations into the acceptance checks. Pure function."""
    checks: List[Check] = []

    # 1. The Peripheral role itself must have reached advertising start; if the
    #    image stopped earlier nothing downstream is worth interpreting.
    if sample.stage is None:
        checks.append(Check("role_started", False,
                            "no 0x12 reply: the probe is not running a BLE "
                            "telemetry image"))
    else:
        checks.append(Check("role_started", sample.stage == STAGE_STARTED,
                            f"stage {_fmt_stage(sample.stage)}"
                            + ("" if sample.stage == STAGE_STARTED
                               else f", expected {_fmt_stage(STAGE_STARTED)}")))

    # 2. The stack accepted the second role. Judged from the latest snapshot:
    #    the Central role is started from a queued TMOS event and its discovery
    #    opens asynchronously, so the very first snapshot can legitimately still
    #    read "not attempted" on a healthy image.
    statuses = sample.scan_link or sample.scan_idle or sample.scan_before
    if statuses is None:
        checks.append(Check("peerscan_accepted", False,
                            "no 0x16 reply: not the observe image"))
    else:
        init = statuses[SCAN_INIT_STATUS]
        start = statuses[SCAN_DEVICE_START_STATUS]
        queue = statuses[SCAN_QUEUE_STATUS]
        disc = statuses[SCAN_DISC_START_STATUS]
        ok = (init == 0 and start == 0 and queue == 0 and disc == 0)

        def _status(name, value):
            if value == PEER_SCAN_NOT_ATTEMPTED:
                return f"{name}=not attempted"
            if name == "queue" and value == PEER_SCAN_QUEUE_NO_TASK:
                return f"{name}=no TMOS task"
            return f"{name}={value}"

        detail = " ".join((_status("init", init), _status("device_start", start),
                           _status("queue", queue), _status("discovery", disc)))
        if init != 0:
            name = diag.STATUS.get(init & 0xFF)
            detail += f" (init rejected: {name or hex(init)})"
        checks.append(Check("peerscan_accepted", ok, detail))

    # 3. Advertising is not starved: a scan from the host saw this device.
    if sample.scan_matched:
        rssi = "?" if sample.scan_rssi is None else f"{sample.scan_rssi} dBm"
        checks.append(Check("advertising", True,
                            f"{sample.scan_name or '?'} rssi {rssi}"))
    else:
        seen = "?" if sample.scan_seen is None else str(sample.scan_seen)
        checks.append(Check("advertising", False,
                            f"host scan did not find the NUS service "
                            f"({seen} advertisements seen)"))

    # 4. The scan actually receives peer advertisements.
    before = sample.scan_before
    idle = sample.scan_idle
    if before is None or idle is None:
        checks.append(Check("peerscan_rx", None,
                            "peer-scan telemetry unavailable"))
    else:
        delta = idle[SCAN_DEVICE_INFO_EVENTS] - before[SCAN_DEVICE_INFO_EVENTS]
        checks.append(Check("peerscan_rx", delta > 0,
                            f"{_fmt_events(before)} -> {_fmt_events(idle)} "
                            f"device info events"))

    # 5. The NUS link still works: a PING is answered with an echoing PONG.
    if sample.connect_error is not None:
        checks.append(Check("nus_link", False, sample.connect_error))
    elif sample.pong is None:
        checks.append(Check("nus_link", False,
                            f"no PONG within the timeout "
                            f"(sent {len(sample.sent_payload)} B)"))
    else:
        ok = sample.pong == sample.sent_payload
        detail = (f"PING {len(sample.sent_payload)} B -> PONG "
                  f"{len(sample.pong)} B")
        if not ok:
            detail += f" payload mismatch ({sample.pong.hex()})"
        checks.append(Check("nus_link", ok, detail))

    # 6. Scanning survives the connection: events keep arriving while linked.
    if idle is None or sample.scan_link is None:
        checks.append(Check("scan_during_link", None,
                            "no peer-scan snapshot while connected"))
    else:
        delta = (sample.scan_link[SCAN_DEVICE_INFO_EVENTS]
                 - idle[SCAN_DEVICE_INFO_EVENTS])
        checks.append(Check("scan_during_link", delta > 0,
                            f"{_fmt_events(idle)} -> "
                            f"{_fmt_events(sample.scan_link)} events while "
                            f"connected"))

    # 7. Link counters moved and nothing was dropped (judged from 0x15).
    if sample.link_before is None or sample.link_after is None:
        checks.append(Check("link_counters", None, "no 0x15 reply"))
    else:
        a, b = sample.link_before, sample.link_after
        drops = (a[LINK_RX_DROPPED] + b[LINK_RX_DROPPED] +
                 a[LINK_TX_DROPPED] + b[LINK_TX_DROPPED] +
                 sum(a[i] + b[i] for i in LINK_TRANSPORT_DROPS))
        moved = (b[LINK_RX_FRAMES] >= a[LINK_RX_FRAMES] and
                 b[LINK_TX_FRAMES] >= a[LINK_TX_FRAMES] and
                 (b[LINK_RX_FRAMES] > a[LINK_RX_FRAMES] or
                  b[LINK_TX_FRAMES] > a[LINK_TX_FRAMES]))
        checks.append(Check("link_counters", moved and drops == 0,
                            f"rx {a[LINK_RX_FRAMES]}->{b[LINK_RX_FRAMES]} "
                            f"tx {a[LINK_TX_FRAMES]}->{b[LINK_TX_FRAMES]} "
                            f"drops {drops}"))

    return checks


# ---------------------------------------------------------------------------
# Hardware runner
# ---------------------------------------------------------------------------


def _find_pong(frames):
    """First PONG in the notification stream, or None.

    The stack echoes the PING payload, so a PONG with a different payload is
    still the reply under test: the verdict layer compares payloads, this only
    finds the frame and lets the response wait end.
    """
    for frame in frames:
        if frame.frame_type == TYPE_PONG:
            return frame
    return None


def _open_hidraw(path):
    """Turn an unusable hidraw node into a clear environment error.

    A node that opens but answers nothing is a device observation (the verdict
    layer reports it); a node that cannot be opened at all means the USB
    readout failed for the whole run, so this is an environment error.
    """
    try:
        fd = os.open(path, os.O_RDWR)
    except OSError as exc:
        raise EnvError(
            f"cannot open {path}: {exc.strerror}; run "
            f"`sudo firmware/tools/enable_dap_access.sh` once, or pass "
            f"--device") from exc
    os.close(fd)
    return path


def _read_diag_words(path, timeout, command, reader):
    """One vendor-command readout; returns the decoded word list or None."""
    response = diag.read_report(path, timeout, command=command)
    return reader(response)


def _read_stage(path, timeout):
    response = diag.read_report(path, timeout, command=CMD_STAGE)
    decoded = diag.decode(response)
    return None if decoded is None else decoded[0]


async def _run_hardware(args) -> Sample:
    try:
        import bleak
    except Exception as exc:  # pragma: no cover - environment dependent
        raise EnvError("bleak is not installed (pip install bleak), or use "
                       "--backend mock") from exc

    path = args.device or diag.find_hidraw()
    if path is None:
        raise EnvError("no 1a86:8019 hidraw device found; is the probe "
                       "plugged in? (first run: sudo "
                       "firmware/tools/enable_dap_access.sh)")
    _open_hidraw(path)

    sample = Sample(sent_payload=args.payload)
    sample.stage = _read_stage(path, args.timeout)
    if sample.stage is not None and sample.stage != STAGE_STARTED:
        # Still worth reporting: the observe image may be failing bring-up.
        sample.notes.append(f"{path}: stage {_fmt_stage(sample.stage)}")
    sample.scan_before = _read_diag_words(
        path, args.timeout, CMD_PEER_SCAN, diag.read_peer_scan)
    sample.link_before = _read_diag_words(
        path, args.timeout, CMD_LINK, diag.read_link)
    if (sample.stage is None and sample.scan_before is None
            and sample.link_before is None):
        sample.notes.append(
            f"{path} answered none of 0x12/0x15/0x16: wrong hidraw node, "
            f"the probe is in the ISP bootloader, or hidraw is not this "
            f"device's")

    scanner = bleak.BleakScanner()
    await scanner.start()
    await asyncio.sleep(args.scan_timeout)
    raw = getattr(scanner, "discovered_devices_and_advertisement_data", {}) or {}
    try:
        await scanner.stop()
    except Exception:
        pass

    advertisements = []
    for address, (device, adv) in raw.items():
        advertisements.append(console.Advertisement(
            address=str(address),
            name=getattr(adv, "local_name", None) or getattr(device, "name", None),
            rssi=getattr(adv, "rssi", None),
            service_uuids=[str(u) for u in
                           (getattr(adv, "service_uuids", None) or [])],
        ))
    sample.scan_seen = len(advertisements)
    matched = console.scan_filter(advertisements, args.service_uuid,
                                  args.name_prefix, args.rssi_min)
    if matched:
        best = max(matched, key=lambda adv: adv.rssi
                   if adv.rssi is not None else -999)
        sample.scan_matched = True
        sample.scan_name = best.name
        sample.scan_rssi = best.rssi

    # Idle scan window: no host link, only the board's own scanning.
    await asyncio.sleep(args.observe_wait)
    sample.scan_idle = _read_diag_words(
        path, args.timeout, CMD_PEER_SCAN, diag.read_peer_scan)

    if sample.scan_matched:
        if console.LINKREF is None:
            raise EnvError("tools/moepcb_link_reference.py is required to "
                           "frame the PING")
        client = bleak.BleakClient(best.address)
        parser = console.LINKREF.Parser()
        frames: List[object] = []

        def on_notify(_sender, data, _frames=frames, _parser=parser):
            # The reference Frame carries `frame_type`/`payload`; keep the
            # parser's own resynchronisation rather than splitting by hand.
            _frames.extend(_parser.feed(bytes(data)))

        try:
            await client.connect()
        except Exception as exc:
            sample.connect_error = f"connect to {best.address} failed: {exc}"
        else:
            try:
                await client.start_notify(args.tx_uuid, on_notify)
                frame = console.encode_frame_from_args(
                    TYPE_PING, args.flags, args.sequence, args.payload)
                await client.write_gatt_char(args.rx_uuid, frame,
                                             response=True)
                deadline = time.monotonic() + args.response_timeout
                while time.monotonic() < deadline:
                    if _find_pong(frames) is not None:
                        break
                    await asyncio.sleep(0.02)
                pong = _find_pong(frames)
                if pong is not None:
                    sample.pong = bytes(pong.payload)
                # Scan window with the link up: the interesting case.
                await asyncio.sleep(args.observe_wait)
                sample.scan_link = _read_diag_words(
                    path, args.timeout, CMD_PEER_SCAN, diag.read_peer_scan)
            except Exception as exc:
                if sample.connect_error is None:
                    sample.connect_error = f"link exchange failed: {exc}"
            finally:
                try:
                    await client.stop_notify(args.tx_uuid)
                except Exception:
                    pass
                try:
                    await client.disconnect()
                except Exception:
                    pass

    sample.link_after = _read_diag_words(
        path, args.timeout, CMD_LINK, diag.read_link)
    return sample


def _mock_sample(payload: bytes) -> Sample:
    """A synthetic all-good sample: the self-check for the verdict layer."""
    words = [0] * 15
    idle = list(words)
    idle[SCAN_DEVICE_INFO_EVENTS] = 17
    link = list(words)
    link[SCAN_DEVICE_INFO_EVENTS] = 23
    link_before = [0] * 15
    link_after = list(link_before)
    link_after[LINK_RX_FRAMES] = 1
    link_after[LINK_TX_FRAMES] = 1
    return Sample(
        stage=STAGE_STARTED,
        scan_before=words,
        scan_idle=idle,
        scan_link=link,
        link_before=link_before,
        link_after=link_after,
        scan_matched=True,
        scan_name="MoEPCB-4EE0",
        scan_rssi=-54,
        scan_seen=102,
        sent_payload=payload,
        pong=payload,
    )


def _last_peer_lines(words: Optional[List[int]]) -> List[str]:
    """The scanner's most recent peer, rendered by the shared decoder.

    Printed on every run so the byte-order cross-check of BLE_DIAG.md can be
    done from this output alone (compare `last_addr_bytes` / `last_adv_data`
    against the host scanner's view of that peer).
    """
    if words is None:
        return []
    return [line for line in diag.describe_peer_scan(words)
            if line.startswith("last")]


def _print_report(sample: Sample, checks: List[Check], backend: str) -> int:
    print(f"Peer-scan co-existence acceptance ({backend})")
    failures = 0
    skipped = 0
    for check in checks:
        if check.ok is True:
            label = "PASS"
        elif check.ok is False:
            label = "FAIL"
            failures += 1
        else:
            label = "SKIP"
            skipped += 1
        print(f"  {label}  {check.name:20s} {check.detail}")
    for note in sample.notes:
        print(f"  note  {note}")

    # Last peer seen, from the snapshot taken with the link up when there was
    # one: after the exchange the scanner is at its most informative.
    for snapshot in (sample.scan_link, sample.scan_idle,
                     sample.scan_before):
        lines = _last_peer_lines(snapshot)
        if lines:
            print("last peer seen by the scanner:")
            for line in lines:
                print(f"  {line}")
            break

    total = len(checks) - skipped
    if failures:
        print(f"verdict: FAIL ({failures} of {total} measured checks failed)")
        return 1
    if skipped:
        print(f"verdict: PASS ({total - failures} passed, {skipped} not "
              f"measured)")
        return 0
    print(f"verdict: PASS (all {total} checks)")
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--backend", choices=("auto", "bleak", "mock"),
                        default="auto",
                        help="mock = run the verdict layer on synthetic data "
                             "(no hardware)")
    parser.add_argument("--device", help="hidraw node (default: auto-detect)")
    parser.add_argument("--service-uuid", default=console._SERVICE_UUID_DEFAULT)
    parser.add_argument("--name-prefix", default=console._NAME_PREFIX_DEFAULT)
    parser.add_argument("--rx-uuid", default=console._RX_UUID_DEFAULT)
    parser.add_argument("--tx-uuid", default=console._TX_UUID_DEFAULT)
    parser.add_argument("--timeout", type=float, default=2.0,
                        help="USB diag read timeout, seconds")
    parser.add_argument("--scan-timeout", type=float, default=10.0,
                        help="host scan window, seconds")
    parser.add_argument("--observe-wait", type=float, default=5.0,
                        help="scan accumulation window, seconds")
    parser.add_argument("--response-timeout", type=float, default=5.0)
    parser.add_argument("--rssi-min", type=int, default=None)
    parser.add_argument("--payload", default="hello",
                        help="PING payload text")
    parser.add_argument("--flags", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--sequence", type=lambda x: int(x, 0), default=0)
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    args.payload = args.payload.encode()

    if args.backend == "mock":
        sample = _mock_sample(args.payload)
        checks = evaluate(sample)
        if args.json:
            print(json.dumps({"sample": sample.to_json(),
                              "checks": [asdict(c) for c in checks]},
                             indent=2, sort_keys=True))
        return _print_report(sample, checks, "mock")

    try:
        sample = asyncio.run(_run_hardware(args))
    except EnvError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    checks = evaluate(sample)
    if args.json:
        print(json.dumps({"sample": sample.to_json(),
                          "checks": [asdict(c) for c in checks]},
                         indent=2, sort_keys=True))
        return 0 if all(c.ok is not False for c in checks) else 1
    return _print_report(sample, checks, "bleak")


if __name__ == "__main__":
    sys.exit(main())
