#!/usr/bin/env python3
"""通过 USB HID 向 ReimuMoePCB DAPLink 发送 CMSIS-DAP 命令，验证命令通路。

用法：
    python3 firmware/tools/dap_probe.py            # 跑 DAP_Info 系列
    python3 firmware/tools/dap_probe.py --swd      # 额外做 SWD 线序测试

前置：先跑一次 `sudo firmware/tools/enable_dap_access.sh`，否则 hidraw 节点
权限是 root-only，会 PermissionError。

CMSIS-DAP over HID：64 字节 DAP 包走 EP1 OUT(0x01) / EP2 IN(0x82)。

注意 Linux hidraw 写语义（血泪教训）：write 缓冲区首字节被内核当作
Report ID。本设备报告描述符无编号报告，ID 恒为 0x00，所以每次必须写
65 字节 = [0x00, 64B DAP包]，内核剥掉首字节后把 64B 发往设备。
若直接写 64 字节且 DAP 命令号恰为 0x00（DAP_Info），首字节会被剥掉，
设备看到错位命令（曾误判为固件吞零，实为脚本帧错误；libusb 纯中断
传输已证明固件端协议完全正确）。读侧：设备发短包（实际响应长度），
hidraw 直接返回实际字节，无前缀。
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
        """发一条 DAP 命令，返回响应字节（超时返回 None）。

        hidraw 写固定 65 字节：[ReportID=0x00, 64B DAP包]。
        """
        if len(req) > REPORT:
            raise ValueError(f"请求 {len(req)}B 超过 {REPORT}B")
        os.write(self.fd, b"\x00" + bytes(req) + b"\x00" * (REPORT - len(req)))
        ready, _, _ = select.select([self.fd], [], [], timeout)
        if not ready:
            return None
        return os.read(self.fd, REPORT)


# DAP_Info 查询项：(DAP_ID_*, 名称)，命令号 ID_DAP_Info = 0x00
INFO_ITEMS = [
    (0x01, "Vendor"),
    (0x02, "Product"),
    (0x03, "Serial"),
    (0x04, "FW Version"),
    (0xF0, "Capabilities"),
    (0xFE, "Packet Count"),
    (0xFF, "Packet Size"),
]


def run_info(dap):
    print("== DAP_Info (命令 0x00) ==")
    ok = 0
    for info_id, name in INFO_ITEMS:
        r = dap.cmd([0x00, info_id])
        if r is None:
            print(f"  {name:<14} 超时无响应")
            continue
        if len(r) < 2 or r[0] != 0x00:
            print(f"  {name:<14} 响应异常: {r.hex()}")
            continue
        n = r[1]
        payload = r[2:2 + n]
        if name == "Packet Count":
            print(f"  {name:<14} {payload[0] if payload else '?'}")
        elif name == "Packet Size":
            val = int.from_bytes(payload[:2], "little") if len(payload) >= 2 else "?"
            print(f"  {name:<14} {val}")
        elif name == "Capabilities":
            print(f"  {name:<14} 0x{payload.hex() if payload else '?'} "
                  f"(bit0=SWD, bit1=JTAG, bit4=Atomic)")
        else:
            print(f"  {name:<14} {payload.decode('latin1')!r} ({n} 字节)")
        ok += 1
    print(f"  -> {ok}/{len(INFO_ITEMS)} 项有响应")
    return ok


def run_swd(dap):
    """SWD 线序自检：只发线序不碰目标，验证 SWJ 层能跑。"""
    print("\n== SWD 线序自检 ==")

    # DAP_Connect(SWD)：期望回 02 01
    r = dap.cmd([0x02, 0x01])
    print(f"  DAP_Connect(SWD)           -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Clock: 设置 1MHz SWD 时钟，期望回 11 00
    r = dap.cmd([0x11] + list((1000000).to_bytes(4, "little")))
    print(f"  DAP_SWJ_Clock(1MHz)        -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Sequence: 发序列，期望回 12 00
    r = dap.cmd([0x12, 0x01, 0xFF])
    print(f"  DAP_SWJ_Sequence           -> {(r.hex() if r else '超时')}")

    # DAP_SWJ_Pins: 空闲读回引脚输入
    r = dap.cmd([0x10, 0x00, 0x00, 0x00])
    print(f"  DAP_SWJ_Pins(空闲)          -> {(r.hex() if r else '超时')}")

    # DAP_Disconnect：期望回 03 00
    r = dap.cmd([0x03])
    print(f"  DAP_Disconnect             -> {(r.hex() if r else '超时')}")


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
