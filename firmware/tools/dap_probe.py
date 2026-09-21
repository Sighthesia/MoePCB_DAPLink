#!/usr/bin/env python3
"""通过 USB HID 向 ReimuMoePCB DAPLink 发送 CMSIS-DAP 命令，验证命令通路。

用法：
    python3 firmware/tools/dap_probe.py            # 跑 DAP_Info 系列
    python3 firmware/tools/dap_probe.py --swd      # 额外做 SWD 线序测试

前置：先跑一次 `sudo firmware/tools/enable_dap_access.sh`，否则 hidraw 节点
权限是 root-only，会 PermissionError。

CMSIS-DAP over HID：请求/响应都是 64 字节报告，走 EP1 OUT(0x01) / EP2 IN(0x82)。
"""
import argparse
import os
import select
import sys

VID, PID = 0x1A86, 0x8019
REPORT = 64


def find_hidraw():
    """找到 1a86:8019 对应的 hidraw 节点。

    注意：/sys/class/hidraw/hidrawN/device/ 下不一定有 idVendor/idProduct 文件，
    可靠来源是 uevent 里的 HID_ID=bus:vendor:product。
    """
    base = "/sys/class/hidraw"
    if not os.path.isdir(base):
        return None
    for name in sorted(os.listdir(base)):
        try:
            uevent = open(os.path.join(base, name, "device", "uevent")).read()
        except OSError:
            continue
        for line in uevent.splitlines():
            if line.startswith("HID_ID="):
                _, vendor, product = line.split("=", 1)[1].split(":")
                if int(vendor, 16) == VID and int(product, 16) == PID:
                    return f"/dev/{name}"
    return None


class DapLink:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR)

    def close(self):
        os.close(self.fd)

    def cmd(self, req, timeout=1.5):
        """发一条命令，返回 64 字节响应（超时返回 None）。"""
        os.write(self.fd, bytes(req) + b"\x00" * (REPORT - len(req)))
        ready, _, _ = select.select([self.fd], [], [], timeout)
        if not ready:
            return None
        return os.read(self.fd, REPORT)


# DAP_Info 查询项（DAP_ID_*）
INFO_ITEMS = [
    (0x01, "Capabilities"),
    (0x02, "Product"),
    (0x03, "Serial"),
    (0x04, "FW Version"),
    (0xF0, "Packet Count"),
    (0xF1, "Packet Size"),
]


def run_info(dap):
    print("== DAP_Info ==")
    ok = 0
    for info_id, name in INFO_ITEMS:
        r = dap.cmd([0x04, info_id])
        if r is None:
            print(f"  {name:<14} 超时无响应")
            continue
        if r[0] != 0x04:
            print(f"  {name:<14} 响应异常: {r.hex()}")
            continue
        n = r[1]
        payload = r[2:2 + n]
        if name in ("Packet Count", "Packet Size"):
            val = int.from_bytes(payload[:2], "little") if n >= 2 else payload[0]
            print(f"  {name:<14} {val}")
        else:
            print(f"  {name:<14} {payload.decode('latin1')!r} ({n} 字节)")
        ok += 1
    print(f"  -> {ok}/{len(INFO_ITEMS)} 项有响应")
    return ok


def run_swd(dap):
    """SWD 线序自检：只发线序不碰目标，验证 SWJ 层能跑。"""
    print("\n== SWD 线序自检 ==")

    # DAP_SWJ_Sequence: 发 8 个 SWD 线时钟（JTAG->SWD 切换序列的一部分）
    r = dap.cmd([0x12, 0x01, 0xFF])
    print(f"  DAP_SWJ_Sequence(1 bit=0xFF) -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Pins: 把 nRESET 拉低再拉高（bit7=1 低电平, value=0），再读回
    r = dap.cmd([0x10, 0x00, 0x00, 0x00])   # Pin Output=0, Pin Select=0, Pin Wait=0
    print(f"  DAP_SWJ_Pins(空闲)          -> {(r.hex() if r else '超时')}")

    # DAP_TransferConfigure: 拿回读的重试次数与超时
    r = dap.cmd([0x04, 0x05])              # 先看 Packet Size
    r = dap.cmd([0x06, 0x00, 0x00, 0x64, 0x00, 0x00])
    print(f"  DAP_TransferConfigure      -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Clock: 设置 1MHz SWD 时钟
    r = dap.cmd([0x11] + list((1000000).to_bytes(4, "little")))
    print(f"  DAP_SWJ_Clock(1MHz)        -> {(r.hex() if r else '超时')}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--swd", action="store_true", help="额外做 SWD 线序自检")
    ap.add_argument("--dev", help="手动指定 hidraw 节点，如 /dev/hidraw5")
    args = ap.parse_args()

    path = args.dev or find_hidraw()
    if not path:
        sys.exit("未找到 1a86:8019 的 hidraw 节点。板子没插？或先跑 "
                 "`sudo firmware/tools/enable_dap_access.sh`")

    print(f"hidraw 节点: {path}\n")
    dap = DapLink(path)
    try:
        ok = run_info(dap)
        if args.swd:
            run_swd(dap)
        sys.exit(0 if ok else 1)
    finally:
        dap.close()


if __name__ == "__main__":
    main()
