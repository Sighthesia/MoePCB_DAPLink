#!/usr/bin/env python3
"""MoEPCB BLE wireless console (host-side, optional bleak backend).

This tool is **diagnostic only**.  It does not claim any real BLE/radio
verification by itself: the WCH BLE package and firmware images are still
blocked (see firmware/tools/BLE_WIRELESS.md).  It selects a peer by the
NUS service UUID (never by a hard-coded address or name suffix), prints the
address and RSSI, can write an encoded MoEPCB frame to the RX
characteristic, subscribe to TX notifications, decode frames, and print
CRC/sequence/link statistics.

Dependency policy:
  * `bleak` is an optional dependency.  Import failure is reported clearly
    and every function that does not require radio I/O keeps working.
  * `--backend mock` (or `MOEPCB_BLE_MOCK=1`) runs entirely without
    hardware and is the default for unit tests / CI.
  * `--backend bleak` requires bleak and an adapter; a missing adapter is a
    runtime error, never a silent pass.
"""

from __future__ import annotations

import argparse
import asyncio
import binascii
import importlib.util
import os
import sys
import time
from dataclasses import dataclass, field
from typing import Any, Callable, Iterable, List, Optional

_SERVICE_UUID_DEFAULT = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
_RX_UUID_DEFAULT = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
_TX_UUID_DEFAULT = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
_NAME_PREFIX_DEFAULT = "MoEPCB-"


def _load_link_reference():
    name = "moepcb_link_reference"
    if name in sys.modules:
        return sys.modules[name]
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name + ".py")
    if not os.path.exists(path):
        return None
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    sys.modules[name] = module
    return module


LINKREF = _load_link_reference()


def normalize_uuid(value: Any) -> str:
    return str(value).strip().lower()


@dataclass
class Advertisement:
    address: str
    name: Optional[str] = None
    rssi: Optional[int] = None
    service_uuids: List[str] = field(default_factory=list)

    def to_dict(self) -> dict:
        return {
            "address": self.address,
            "name": self.name,
            "rssi": self.rssi,
            "service_uuids": list(self.service_uuids),
        }


def advertisement_matches(adv: Advertisement, service_uuid: str,
                          name_prefix: Optional[str] = None) -> bool:
    """Service UUID is mandatory; name prefix is an optional second filter."""
    wanted = normalize_uuid(service_uuid)
    if wanted not in [normalize_uuid(u) for u in adv.service_uuids]:
        return False
    if name_prefix:
        short = name_prefix.rstrip("-")
        if adv.name is not None:
            ok = (adv.name.startswith(name_prefix)
                  or adv.name == short
                  or adv.name.startswith(short + "-"))
            if not ok:
                return False
    return True


def scan_filter(advertisements: Iterable[Advertisement], service_uuid: str,
                name_prefix: Optional[str] = None,
                rssi_min: Optional[int] = None) -> List[Advertisement]:
    out = []
    for adv in advertisements:
        if not advertisement_matches(adv, service_uuid, name_prefix):
            continue
        if rssi_min is not None and (adv.rssi is None or adv.rssi < rssi_min):
            continue
        out.append(adv)
    out.sort(key=lambda a: (a.rssi is not None, a.rssi if a.rssi is not None else -10**9),
             reverse=True)
    return out


def _format_frame(frame: Any) -> str:
    if LINKREF is None:
        return repr(frame)
    payload = getattr(frame, "payload", b"")
    try:
        hex_payload = payload.hex()
    except Exception:
        hex_payload = binascii.hexlify(bytes(payload)).decode("ascii", "replace")
    return ("Frame(version=%d, type=0x%02X, flags=0x%02X, seq=%d, len=%d, payload=%s)"
            % (frame.version, frame.frame_type, frame.flags, frame.sequence,
               len(payload), hex_payload))


@dataclass
class LinkStats:
    frames_decoded: int = 0
    crc_errors: int = 0
    length_errors: int = 0
    version_errors: int = 0
    duplicates: int = 0
    stale_drops: int = 0
    unknown_types: int = 0
    tx_frames: int = 0
    rx_bytes: int = 0
    connection_resets: int = 0

    def to_dict(self) -> dict:
        import dataclasses
        return dataclasses.asdict(self)


class ConsoleParser:
    """Small adapter around the project reference parser, when available."""

    def __init__(self):
        self.parser = LINKREF.Parser() if (LINKREF is not None
                                            and hasattr(LINKREF, "Parser")) else None
        self.sequence = LINKREF.SequenceState() if (LINKREF is not None
                                                   and hasattr(LINKREF, "SequenceState")) else None
        self.stats = LinkStats()

    def feed(self, data: bytes) -> List[Any]:
        self.stats.rx_bytes += len(data)
        if self.parser is None:
            return []
        try:
            frames = self.parser.feed(data)
        except Exception:
            frames = []
        if hasattr(self.parser, "crc_errors"):
            self.stats.crc_errors = int(self.parser.crc_errors)
        if hasattr(self.parser, "length_errors"):
            self.stats.length_errors = int(self.parser.length_errors)
        if hasattr(self.parser, "version_errors"):
            self.stats.version_errors = int(self.parser.version_errors)
        result = []
        for frame in frames or []:
            self.stats.frames_decoded += 1
            if getattr(frame, "flags", 0) & 0x80:
                self.stats.connection_resets += 1
            if self.sequence is not None:
                try:
                    verdict = self.sequence.accept(frame.sequence,
                                                  flags=getattr(frame, "flags", 0))
                    # Verdict constants: DUPLICATE=0, NEW=1, STALE=-1
                    if verdict == 0:
                        self.stats.duplicates += 1
                    elif verdict == -1:
                        self.stats.stale_drops += 1
                except Exception:
                    pass
            result.append(frame)
        return result

    def print_frames(self, frames: Iterable[Any]) -> None:
        for frame in frames:
            print("  RX frame: " + _format_frame(frame))
            if self.sequence is not None:
                try:
                    print("    sequence verdict tracked")
                except Exception:
                    pass


def encode_frame_from_args(frame_type: int, flags: int, sequence: int,
                           payload: bytes) -> bytes:
    if LINKREF is None:
        raise RuntimeError("moepcb_link_reference.py is required to encode frames")
    Frame = LINKREF.Frame
    frame = Frame(version=LINKREF.MOEPCB_LINK_VERSION,
                  frame_type=frame_type, flags=flags, sequence=sequence,
                  payload=payload)
    return LINKREF.encode_frame(frame)


# ---------------------------------------------------------------------------
# Backends
# ---------------------------------------------------------------------------


class MockBleBackend:
    """In-memory backend used for CI and unit tests (no hardware)."""

    def __init__(self, advertisements: Optional[List[Advertisement]] = None):
        self.advertisements = list(advertisements or [])
        self.connected_address: Optional[str] = None
        self.writes: List[bytes] = []
        self.notified: List[bytes] = []
        self._notify_callbacks: dict = {}

    def scan(self, service_uuid: str, name_prefix: Optional[str] = None,
             timeout: float = 1.0, rssi_min: Optional[int] = None) -> List[Advertisement]:
        return scan_filter(self.advertisements, service_uuid, name_prefix, rssi_min)

    def connect(self, address: str) -> None:
        self.connected_address = address

    def disconnect(self) -> None:
        self.connected_address = None

    def write(self, uuid: str, data: bytes) -> None:
        if self.connected_address is None:
            raise RuntimeError("not connected")
        self.writes.append(bytes(data))

    def subscribe(self, uuid: str, callback: Callable[[bytes], None],
                  duration: float = 1.0) -> None:
        if self.connected_address is None:
            raise RuntimeError("not connected")
        self._notify_callbacks[uuid] = callback
        # Mock backend never produces live notifications; tests push via push_notify().
        deadline = time.monotonic() + duration
        while time.monotonic() < deadline:
            time.sleep(min(0.05, deadline - time.monotonic()))
        # Drain any queued mock notifications
        for payload in list(self.notified):
            try:
                callback(payload)
            except Exception:
                pass
        self.notified.clear()

    def push_notify(self, data: bytes) -> None:
        self.notified.append(bytes(data))


class BleakBackend:
    """Optional bleak backend.  Imported lazily so missing dependency is clear."""

    def __init__(self):
        try:
            import bleak  # type: ignore
        except Exception as exc:  # pragma: no cover - environment dependent
            raise RuntimeError(
                "bleak is not installed; install it explicitly (pip install bleak) "
                "or use --backend mock") from exc
        self.bleak = bleak

    def scan(self, service_uuid: str, name_prefix: Optional[str] = None,
             timeout: float = 5.0, rssi_min: Optional[int] = None) -> List[Advertisement]:
        async def _scan():
            scanner = self.bleak.BleakScanner()
            await scanner.start()
            await asyncio.sleep(timeout)
            raw = getattr(scanner, "discovered_devices_and_advertisement_data", {})
            await scanner.stop()
            ads = []
            for address, (device, adv) in (raw or {}).items():
                uuids = [str(u) for u in (getattr(adv, "service_uuids", None) or [])]
                name = getattr(adv, "local_name", None) or getattr(device, "name", None)
                rssi = getattr(adv, "rssi", None)
                if rssi is None:
                    rssi = getattr(device, "rssi", None)
                ads.append(Advertisement(address=str(address), name=name,
                                        rssi=rssi, service_uuids=uuids))
            filtered = scan_filter(ads, service_uuid, name_prefix, rssi_min)
            return filtered
        return asyncio.run(_scan())

    def connect(self, address: str) -> Any:
        async def _connect():
            client = self.bleak.BleakClient(address)
            await client.connect()
            return client
        client = asyncio.run(_connect())
        self._client = client
        self._address = address
        return client

    def disconnect(self) -> None:
        client = getattr(self, "_client", None)
        if client is None:
            return
        async def _disc():
            try:
                await client.disconnect()
            except Exception:
                pass
        try:
            asyncio.run(_disc())
        except Exception:
            pass
        self._client = None

    def write(self, uuid: str, data: bytes) -> None:
        client = getattr(self, "_client", None)
        if client is None:
            raise RuntimeError("not connected")
        async def _write():
            await client.write_gatt_char(uuid, bytes(data), response=True)
        asyncio.run(_write())

    def subscribe(self, uuid: str, callback: Callable[[bytes], None],
                  duration: float = 5.0) -> None:
        client = getattr(self, "_client", None)
        if client is None:
            raise RuntimeError("not connected")

        def _cb(sender, data):
            try:
                callback(bytes(data))
            except Exception:
                pass

        async def _sub():
            await client.start_notify(uuid, _cb)
            await asyncio.sleep(duration)
            try:
                await client.stop_notify(uuid)
            except Exception:
                pass
        asyncio.run(_sub())


def build_backend(choice: str, mock_advertisements: Optional[List[Advertisement]] = None):
    if choice == "mock":
        return MockBleBackend(mock_advertisements)
    if choice == "bleak":
        return BleakBackend()
    # auto
    env = os.environ.get("MOEPCB_BLE_MOCK", "")
    if env in ("1", "true", "TRUE", "yes"):
        return MockBleBackend(mock_advertisements)
    try:
        return BleakBackend()
    except RuntimeError:
        return MockBleBackend(mock_advertisements)


def make_default_mock_advertisements() -> List[Advertisement]:
    return [
        Advertisement(address="AA:BB:CC:DD:EE:01", name="MoEPCB-1234",
                     rssi=-42, service_uuids=[_SERVICE_UUID_DEFAULT]),
        Advertisement(address="AA:BB:CC:DD:EE:02", name="MoEPCB-5678",
                     rssi=-55, service_uuids=[_SERVICE_UUID_DEFAULT]),
        Advertisement(address="AA:BB:CC:DD:EE:03", name="Stranger",
                     rssi=-30, service_uuids=["12345678-1234-1234-1234-1234567890ab"]),
    ]


def cmd_scan(args, backend) -> int:
    advertisements = backend.scan(args.service_uuid, args.name_prefix,
                                 timeout=args.timeout, rssi_min=args.rssi_min)
    if args.json:
        import json
        print(json.dumps([a.to_dict() for a in advertisements], indent=2))
        return 0
    if not advertisements:
        print("No matching advertisements found "
              "(service UUID %s, name prefix %r)." % (args.service_uuid, args.name_prefix))
        return 1
    print("Found %d matching advertisement(s):" % len(advertisements))
    for adv in advertisements:
        print("  %s  name=%r  rssi=%s" % (adv.address,
                                           adv.name if adv.name is not None else "(none)",
                                           adv.rssi if adv.rssi is not None else "?"))
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    p = argparse.ArgumentParser(
        prog="moepcb_ble_console.py",
        description="Host-side diagnostic for the MoEPCB BLE NUS UART link "
                    "(radio/WCH package may be absent; use --backend mock for CI).")
    p.add_argument("--backend", choices=("auto", "bleak", "mock"), default="auto")
    p.add_argument("--service-uuid", default=_SERVICE_UUID_DEFAULT)
    p.add_argument("--name-prefix", default=_NAME_PREFIX_DEFAULT,
                   help="Optional device-name prefix filter (default: MoEPCB-). "
                        "Pass an empty string to disable the name filter.")
    p.add_argument("--rx-uuid", default=_RX_UUID_DEFAULT)
    p.add_argument("--tx-uuid", default=_TX_UUID_DEFAULT)
    p.add_argument("--timeout", type=float, default=5.0)
    p.add_argument("--rssi-min", type=int, default=None)
    p.add_argument("--scan", action="store_true", help="Scan and list matching advertisements.")
    p.add_argument("--connect", metavar="ADDRESS",
                   help="Connect to an explicit address (no default address).")
    p.add_argument("--best", action="store_true",
                   help="After scanning, connect to the highest-RSSI match.")
    p.add_argument("--write-hex", metavar="HEX",
                   help="Write an already-encoded frame (hex) to RX.")
    p.add_argument("--send-type", type=lambda x: int(x, 0), default=None,
                   help="Build and send a frame of this type (integer or 0x..).")
    p.add_argument("--flags", type=lambda x: int(x, 0), default=0)
    p.add_argument("--sequence", type=lambda x: int(x, 0), default=0)
    p.add_argument("--payload-hex", default="")
    p.add_argument("--payload-text", default="")
    p.add_argument("--subscribe-duration", type=float, default=5.0)
    p.add_argument("--no-subscribe", action="store_true")
    p.add_argument("--decode-hex", metavar="HEX",
                   help="Decode a frame (hex) and print CRC/sequence info.")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)

    if args.name_prefix == "":
        args.name_prefix = None

    # decode-only path needs no backend
    if args.decode_hex:
        try:
            raw = bytes.fromhex(args.decode_hex.replace(":", "").replace(" ", ""))
        except ValueError as exc:
            print("invalid hex: %s" % exc, file=sys.stderr)
            return 2
        print("bytes: %s" % raw.hex())
        if LINKREF is not None:
            try:
                frame = LINKREF.decode_frame(raw)
                print("decoded: " + _format_frame(frame))
                seq_parser = LINKREF.SequenceState()
                verdict = seq_parser.accept(frame.sequence, flags=frame.flags)
                verdict_name = {1: "NEW", 0: "DUPLICATE", -1: "STALE"}.get(verdict, str(verdict))
                print("sequence verdict: %s (generation=%d)" % (verdict_name, seq_parser.generation))
            except Exception as exc:
                print("decode error: %s" % exc, file=sys.stderr)
                return 1
        else:
            print("reference module unavailable; cannot decode", file=sys.stderr)
            return 1
        return 0

    mock_ads = make_default_mock_advertisements() if args.backend == "mock" or (
        args.backend == "auto" and os.environ.get("MOEPCB_BLE_MOCK") in ("1", "true", "TRUE", "yes")) else None
    backend = build_backend(args.backend, mock_ads)

    # scan
    advertisements = backend.scan(args.service_uuid, args.name_prefix,
                                 timeout=args.timeout, rssi_min=args.rssi_min)
    if args.scan or not (args.connect or args.best or args.write_hex
                          or args.send_type is not None):
        rc = cmd_scan(args, backend)
        # still fall through only if user requested connect/best
        if not (args.connect or args.best):
            return rc

    if args.write_hex or args.send_type is not None:
        # ensure advertisement list for selection
        if not advertisements:
            advertisements = backend.scan(args.service_uuid, args.name_prefix,
                                         timeout=args.timeout, rssi_min=args.rssi_min)

    # select device
    address = args.connect
    selected = None
    if address is None and (args.best or args.connect is None and (args.write_hex or args.send_type is not None)):
        if not advertisements:
            print("no matching advertisement; cannot connect", file=sys.stderr)
            return 1
        selected = advertisements[0]
        address = selected.address
    if selected is None:
        for adv in advertisements:
            if adv.address.lower() == (address or "").lower():
                selected = adv
                break

    cp = ConsoleParser()

    # write/subscribe session
    if address is not None:
        print("Connecting to %s ..." % address)
        if selected is not None:
            print("  name=%r  rssi=%s" % (selected.name, selected.rssi))
        try:
            backend.connect(address)
        except Exception as exc:
            print("connect failed: %s" % exc, file=sys.stderr)
            return 1
        print("Connected.")

        # prepare frame bytes
        frame_bytes = None
        if args.write_hex:
            try:
                frame_bytes = bytes.fromhex(args.write_hex.replace(":", "").replace(" ", ""))
            except ValueError as exc:
                print("invalid --write-hex: %s" % exc, file=sys.stderr)
                backend.disconnect()
                return 2
        elif args.send_type is not None:
            if args.payload_hex:
                payload = bytes.fromhex(args.payload_hex.replace(":", "").replace(" ", ""))
            elif args.payload_text:
                payload = args.payload_text.encode()
            else:
                payload = b""
            try:
                frame_bytes = encode_frame_from_args(args.send_type, args.flags,
                                                    args.sequence, payload)
            except Exception as exc:
                print("encode failed: %s" % exc, file=sys.stderr)
                backend.disconnect()
                return 2

        def on_notify(data: bytes):
            frames = cp.feed(data)
            if frames:
                cp.print_frames(frames)
            else:
                # maybe still print raw
                print("  TX notify (%d bytes): %s" % (len(data), data.hex()))
            print("  stats: %s" % cp.stats.to_dict())

        # write first
        if frame_bytes is not None:
            print("Writing %d bytes to RX %s: %s" % (len(frame_bytes), args.rx_uuid, frame_bytes.hex()))
            try:
                backend.write(args.rx_uuid, frame_bytes)
            except Exception as exc:
                print("write failed: %s" % exc, file=sys.stderr)

        if not args.no_subscribe:
            try:
                backend.subscribe(args.tx_uuid, on_notify, duration=args.subscribe_duration)
            except Exception as exc:
                print("subscribe failed: %s" % exc, file=sys.stderr)

        backend.disconnect()
        print("Disconnected.")
        print("Final stats: %s" % cp.stats.to_dict())

    return 0


if __name__ == "__main__":
    raise SystemExit(main())