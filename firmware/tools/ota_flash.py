#!/usr/bin/env python3
"""MoePCB OTA firmware updater (USB hidraw & BLE NUS).

Works with:
  - App mode (Slot B staging -> Bootloader swap B->A -> reboot)
  - Bootloader DFU recovery mode (direct Slot A write -> reboot)

Examples:
  python3 firmware/tools/ota_flash.py --info
  python3 firmware/tools/ota_flash.py --flash firmware/build/cirno_app_vcp.bin
  python3 firmware/tools/ota_flash.py --enter-dfu
  python3 firmware/tools/ota_flash.py --ble --flash firmware/build/cirno_app_vcp.bin
"""

from __future__ import annotations

import argparse
import asyncio
import glob
import os
import pathlib
import select
import struct
import sys
import zlib
from typing import Callable

VID = 0x1A86
PID = 0x8019

OTA_RSP_MAGIC = 0x69
OTA_AUTH_MAGIC = 0xA5
OTA_OP_INFO = 0x00
OTA_OP_BEGIN = 0x01
OTA_OP_DATA = 0x02
OTA_OP_COMMIT = 0x03
OTA_OP_ABORT = 0x04
OTA_OP_REBOOT = 0x05

STATUS_NAMES = {
    0: "OK",
    1: "BAD_ARG",
    2: "BAD_BOARD",
    3: "TOO_LARGE",
    4: "NOT_ACTIVE",
    5: "BAD_OFFSET",
    6: "FLASH_ERR",
    7: "CRC_MISMATCH",
    8: "BAD_IMAGE",
    9: "UNKNOWN_OP",
}
BOARD_NAMES = {1: "Cirno", 2: "Reimu"}
MODE_NAMES = {0: "App (Slot B staging)", 1: "Bootloader (Slot A direct)"}
STATE_NAMES = {0: "IDLE", 1: "PENDING", 2: "CONFIRMED", 3: "FAILED"}

NUS_SVC_UUID = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX_UUID = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
NUS_TX_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"


def crc16_ccitt(data: bytes) -> int:
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ (0x1021 if (c & 0x8000) else 0)) & 0xFFFF
    return c


def find_hidraw() -> str:
    for path in sorted(glob.glob("/dev/hidraw*")):
        name = os.path.basename(path)
        uevent = f"/sys/class/hidraw/{name}/device/uevent"
        try:
            text = pathlib.Path(uevent).read_text(errors="ignore")
        except OSError:
            continue
        if f"{VID:04X}:{PID:04X}" in text.upper() or f"{VID:08X}:{PID:08X}" in text.upper():
            return path
    raise RuntimeError("No MoePCB HID device (1a86:8019) found in /dev/hidraw*")


class UsbHidTransport:
    def __init__(self, path: str):
        self.path = path
        self.fd = os.open(path, os.O_RDWR)

    def close(self) -> None:
        os.close(self.fd)

    def exchange_ota(self, payload: bytes, timeout: float = 3.0) -> bytes:
        pkt = bytes([0x00, 0x80, 0x29]) + payload
        if len(pkt) > 65:
            raise ValueError(f"HID packet too large: {len(pkt)}")
        pkt = pkt + b"\x00" * (65 - len(pkt))
        os.write(self.fd, pkt)
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            raise TimeoutError("HID response timed out")
        raw = os.read(self.fd, 64)
        if len(raw) < 4 or raw[0] != 0x80 or raw[1] != OTA_RSP_MAGIC:
            raise RuntimeError(f"Unexpected HID OTA reply: {raw[:12].hex()}")
        return raw[1:]


class BleNusTransport:
    def __init__(self, address: str | None = None):
        self.address = address
        self.client = None
        self.seq = 0
        self._buf = bytearray()
        self._fut: asyncio.Future[bytes] | None = None

    async def connect(self) -> None:
        from bleak import BleakClient, BleakScanner

        target = self.address
        if target is None:
            devices = await BleakScanner.discover(timeout=5.0)
            for d in devices:
                if d.name and d.name.startswith("MoEPCB"):
                    target = d.address
                    break
        if target is None:
            raise RuntimeError("No MoEPCB BLE device found")
        self.client = BleakClient(target)
        await self.client.connect()
        if hasattr(self.client._backend, "_acquire_mtu"):
            try:
                await self.client._backend._acquire_mtu()
            except Exception:
                pass
        await self.client.start_notify(NUS_TX_UUID, self._on_notify)

    async def close(self) -> None:
        if self.client is not None:
            await self.client.disconnect()

    def _on_notify(self, _sender: int, data: bytearray) -> None:
        self._buf.extend(data)
        while len(self._buf) >= 10:
            if self._buf[0] != 0x4D or self._buf[1] != 0x50 or self._buf[2] != 0x01:
                del self._buf[0]
                continue
            plen = self._buf[6] | (self._buf[7] << 8)
            total = 10 + plen
            if len(self._buf) < total:
                return
            frame = bytes(self._buf[:total])
            del self._buf[:total]
            got_crc = frame[-2] | (frame[-1] << 8)
            if crc16_ccitt(frame[2:-2]) != got_crc:
                continue
            if frame[3] == 0x11 and self._fut and not self._fut.done():
                self._fut.set_result(frame[8:-2])

    async def exchange_ota(self, payload: bytes, timeout: float = 6.0) -> bytes:
        assert self.client is not None
        cmd = bytes([0x32]) + payload
        flags = 0x81 if self.seq == 0 else 0x01
        body = bytes([0x01, 0x10, flags, self.seq & 0xFF, len(cmd) & 0xFF, (len(cmd) >> 8) & 0xFF]) + cmd
        crc = crc16_ccitt(body)
        frame = b"MP" + body + struct.pack("<H", crc)
        self.seq = (self.seq + 1) & 0xFF
        loop = asyncio.get_running_loop()
        self._fut = loop.create_future()
        mtu = getattr(self.client, "mtu_size", 23) or 23
        step = max(20, min(244, mtu - 3))
        for off in range(0, len(frame), step):
            last = (off + step) >= len(frame)
            await self.client.write_gatt_char(
                NUS_RX_UUID, frame[off : off + step], response=last
            )
        rsp = await asyncio.wait_for(self._fut, timeout=timeout)
        if len(rsp) < 3 or rsp[0] != OTA_RSP_MAGIC:
            raise RuntimeError(f"Unexpected BLE OTA reply: {rsp[:12].hex()}")
        return rsp


def parse_info(rsp: bytes) -> dict:
    if rsp[1] != 0 or len(rsp) < 21:
        raise RuntimeError(f"OTA_INFO failed: {STATUS_NAMES.get(rsp[1], rsp[1])}")
    proto, mode, board, state, slot_size, max_chunk, written, target_size = struct.unpack_from(
        "<BBBBIHII", rsp, 3
    )
    return {
        "proto": proto,
        "mode": mode,
        "board_id": board,
        "state": state,
        "slot_size": slot_size,
        "max_chunk": max_chunk,
        "written": written,
        "target_size": target_size,
    }


def check_status(rsp: bytes, op_name: str) -> None:
    if rsp[1] != 0:
        raise RuntimeError(f"{op_name} failed: {STATUS_NAMES.get(rsp[1], hex(rsp[1]))}")


def run_sync_ota(
    exchange: Callable[[bytes], bytes],
    fw_path: pathlib.Path | None,
    info_only: bool,
    enter_dfu: bool,
    reboot_only: bool,
) -> None:
    info = parse_info(exchange(bytes([OTA_OP_INFO])))
    print(
        f"Board={BOARD_NAMES.get(info['board_id'], info['board_id'])} "
        f"Mode={MODE_NAMES.get(info['mode'], info['mode'])} "
        f"State={STATE_NAMES.get(info['state'], info['state'])} "
        f"Slot={info['slot_size']}B Chunk={info['max_chunk']}B"
    )
    if info_only:
        return
    if enter_dfu:
        check_status(exchange(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 1])), "OTA_REBOOT(DFU)")
        print("Rebooting into USB HID Bootloader...")
        return
    if reboot_only:
        check_status(exchange(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 0])), "OTA_REBOOT")
        print("Rebooting...")
        return
    assert fw_path is not None
    data = fw_path.read_bytes()
    crc = zlib.crc32(data) & 0xFFFFFFFF
    if len(data) > info["slot_size"]:
        raise RuntimeError(f"Firmware {len(data)} B exceeds slot size {info['slot_size']} B")

    begin_req = struct.pack("<BBBII", OTA_OP_BEGIN, OTA_AUTH_MAGIC, info["board_id"], len(data), crc)
    check_status(exchange(begin_req), "OTA_BEGIN")

    chunk = info["max_chunk"]
    off = 0
    while off < len(data):
        part = data[off : off + chunk]
        req = struct.pack("<BIB", OTA_OP_DATA, off, len(part)) + part
        rsp = exchange(req)
        check_status(rsp, f"OTA_DATA@{off}")
        off += len(part)
        if off == len(data) or (off % (chunk * 32)) == 0:
            pct = off * 100.0 / len(data)
            print(f"\rFlashing: {off}/{len(data)} B ({pct:5.1f}%)", end="", flush=True)
    print()

    commit_req = struct.pack("<BII", OTA_OP_COMMIT, len(data), crc)
    check_status(exchange(commit_req), "OTA_COMMIT")
    print(f"Verified OK (CRC32=0x{crc:08X}). Rebooting...")
    check_status(exchange(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 0])), "OTA_REBOOT")


async def run_ble_ota(
    address: str | None,
    fw_path: pathlib.Path | None,
    info_only: bool,
    enter_dfu: bool,
    reboot_only: bool,
) -> None:
    tr = BleNusTransport(address)
    await tr.connect()
    try:
        info = parse_info(await tr.exchange_ota(bytes([OTA_OP_INFO])))
        print(
            f"BLE Board={BOARD_NAMES.get(info['board_id'], info['board_id'])} "
            f"State={STATE_NAMES.get(info['state'], info['state'])} "
            f"Slot={info['slot_size']}B Chunk={info['max_chunk']}B"
        )
        if info_only:
            return
        if enter_dfu:
            check_status(await tr.exchange_ota(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 1])), "OTA_REBOOT(DFU)")
            return
        if reboot_only:
            check_status(await tr.exchange_ota(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 0])), "OTA_REBOOT")
            return
        assert fw_path is not None
        data = fw_path.read_bytes()
        crc = zlib.crc32(data) & 0xFFFFFFFF
        begin_req = struct.pack("<BBBII", OTA_OP_BEGIN, OTA_AUTH_MAGIC, info["board_id"], len(data), crc)
        check_status(await tr.exchange_ota(begin_req), "OTA_BEGIN")
        chunk = info["max_chunk"]
        off = 0
        while off < len(data):
            part = data[off : off + chunk]
            req = struct.pack("<BIB", OTA_OP_DATA, off, len(part)) + part
            check_status(await tr.exchange_ota(req), f"OTA_DATA@{off}")
            off += len(part)
            print(f"\rBLE OTA: {off}/{len(data)} B ({off * 100.0 / len(data):5.1f}%)", end="", flush=True)
        print()
        commit_req = struct.pack("<BII", OTA_OP_COMMIT, len(data), crc)
        check_status(await tr.exchange_ota(commit_req), "OTA_COMMIT")
        print(f"Verified OK (CRC32=0x{crc:08X}). Rebooting...")
        check_status(await tr.exchange_ota(bytes([OTA_OP_REBOOT, OTA_AUTH_MAGIC, 0])), "OTA_REBOOT")
    finally:
        await tr.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="MoePCB USB/BLE OTA firmware updater")
    ap.add_argument("--ble", action="store_true", help="Use BLE NUS instead of USB hidraw")
    ap.add_argument("--address", help="BLE MAC address (auto-scan MoEPCB-* if omitted)")
    ap.add_argument("--hidraw", help="Explicit /dev/hidrawN path")
    ap.add_argument("--info", action="store_true", help="Query OTA / bootloader info only")
    ap.add_argument("--flash", type=pathlib.Path, help="Path to *_app_vcp.bin firmware image")
    ap.add_argument("--enter-dfu", action="store_true", help="Reboot device into USB HID Bootloader")
    ap.add_argument("--reboot", action="store_true", help="Reboot device normally")
    args = ap.parse_args()

    if not (args.info or args.flash or args.enter_dfu or args.reboot):
        ap.error("Specify one of --info, --flash, --enter-dfu, or --reboot")

    if args.ble:
        asyncio.run(run_ble_ota(args.address, args.flash, args.info, args.enter_dfu, args.reboot))
        return 0

    path = args.hidraw or find_hidraw()
    tr = UsbHidTransport(path)
    try:
        run_sync_ota(tr.exchange_ota, args.flash, args.info, args.enter_dfu, args.reboot)
    finally:
        tr.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
