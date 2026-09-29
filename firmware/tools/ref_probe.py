#!/usr/bin/env python3
"""用第三方 CMSIS-DAP 当参考探针读 DP IDCODE。

用途是判决"目标/接线有问题"还是"我们的探针有问题"：同一套线、同一个目标，
换一块别人做的探针再读一次。这是本项目 SWD 排障里唯一能一刀切开的手段，
缺了它就只能靠推理，容易把我们自己的固件 bug 误判成硬件问题。

支持两种传输，自动挑能通的那个：
  * HID      —— CMSIS-DAP v1 报告，65 字节，首字节 0x00（wchisp 风格的 1a86:8019）
  * 批量端点 —— 接口 0 厂商类，裸 DAP 命令 + 补零 64 字节

命令集是实测出来的，别照 v1/v2 规范想当然：
  * 接受 0x00..0x13，**0x14 被拒**（回 1 字节 ff）。v1 和 v2 的
    DAP_SWJ_Configure 都是 0x14，所以这块探针两套都不完全符合。
  * DAP_SWJ_Pins/Clock/Sequence = 0x11/0x12/0x13（和 v1 一致）。
  * DAP_Transfer 响应 = <回显 0x05><传输计数><ACK>[<数据>]，
    ACK 0x07 = 目标无应答，0x01 = OK。
  * DAP_Info 的 info ID 不是标准映射：0x04 回协议版本串，0x05 回厂商串 "XRUSB"，
    能力位不在这两个 ID 上。

用法:
    python3 firmware/tools/ref_probe.py --list
    python3 firmware/tools/ref_probe.py --dev 0d28:2040
    python3 firmware/tools/ref_probe.py --dev 1a86:8019
"""
import argparse
import os
import struct
import sys
import time

# --- DAP 命令号（见文件头：这块探针接受 0x00..0x13）---
DAP_INFO = 0x00
DAP_CONNECT, DAP_DISCONNECT = 0x02, 0x03
DAP_TRANSFER = 0x05
DAP_SWJ_PINS, DAP_SWJ_CLOCK = 0x11, 0x12
DAP_SWJ_SEQUENCE = 0x13

REPORT = 64

ACK = {0x00: "0x00 OK(无动作)", 0x01: "0x01 0b001 OK", 0x02: "0x02 0b010 WAIT",
       0x04: "0x04 0b100 FAULT", 0x07: "0x07 0b111 无应答"}


def find_hidraw(vid, pid):
    """按 USB ID 找 hidraw 节点。VID:PID 在各厂商命名里大小写不一，两种都试。"""
    want = {f"{vid:04x}:{pid:04x}".lower(), f"{vid:04X}:{pid:04X}".lower()}
    for n in sorted(os.listdir("/sys/class/hidraw")):
        uevent = f"/sys/class/hidraw/{n}/device/uevent"
        try:
            with open(uevent) as f:
                text = f.read().lower()
        except OSError:
            continue
        if any(k in text for k in want):
            return f"/dev/{n}"
    return None


class HidProbe:
    """CMSIS-DAP v1 走 HID 报告。"""
    kind = "HID"

    def __init__(self, path):
        self.path = path
        self.fd = os.open(path, os.O_RDWR)

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def cmd(self, body, timeout=2.0):
        """写 65 字节 [0x00][命令...]，读回 65 字节，载荷从第 2 字节取。"""
        pkt = b"\x00" + bytes(body)
        pkt += b"\x00" * (REPORT - len(pkt))
        os.write(self.fd, pkt)
        for _ in range(3):
            r, _, _ = select_read(self.fd, timeout)
            if r and len(r) >= 2 and r[1] == body[0]:
                return r[2:]
        return b""


class BulkProbe:
    """v1 命令集走厂商类批量端点，裸命令无前导字节。"""
    kind = "批量端点"

    def __init__(self, vid, pid):
        import usb.core
        self.dev = usb.core.find(idVendor=vid, idProduct=pid)
        if self.dev is None:
            raise RuntimeError("找不到设备")
        eps = {}
        for cfg in self.dev:
            for intf in cfg:
                if intf.bInterfaceNumber == 0:
                    for ep in intf:
                        eps["in" if ep.bEndpointAddress & 0x80 else "out"] = ep
        if "in" not in eps or "out" not in eps:
            raise RuntimeError("接口 0 没有批量端点")
        self.out, self.inp = eps["out"], eps["in"]
        self.path = f"{vid:04x}:{pid:04x} 批量"

    def close(self):
        pass

    def cmd(self, body, timeout=1.0):
        body = bytes(body)
        self.out.write(body + b"\x00" * (REPORT - len(body)), timeout=int(timeout * 1000))
        for _ in range(2):
            try:
                raw = bytes(self.inp.read(REPORT, timeout=int(timeout * 1000)))
            except Exception:
                continue
            if raw and raw[0] == body[0]:
                return raw[1:]
        return b""


def select_read(fd, timeout):
    import select
    r, _, _ = select.select([fd], [], [], timeout)
    return (os.read(fd, REPORT + 1) if r else b""), None, None


def open_probe(spec):
    """spec 形如 0d28:2040 或 hid:1a86:8019。"""
    if spec.startswith("hid:"):
        node = find_hidraw(*parse_id(spec[4:]))
        if node is None:
            raise RuntimeError(f"找不到 {spec} 的 hidraw 节点")
        return HidProbe(node)
    vid, pid = parse_id(spec)
    try:
        return BulkProbe(vid, pid)
    except ImportError:
        pass
    except Exception:
        pass
    node = find_hidraw(vid, pid)
    if node:
        return HidProbe(node)
    raise RuntimeError(f"{spec} 既没有批量端点也没有 hidraw 节点")


def parse_id(s):
    a, b = s.split(":")
    return int(a, 16), int(b, 16)


def describe(d):
    ver = d.cmd([DAP_INFO, 0x04])
    txt = ""
    if ver:
        ln = ver[0] if ver else 0
        raw = ver[1:1 + ln] if ln else ver
        txt = raw.split(b"\x00")[0].decode("ascii", "replace")
    return ver, txt


def read_idcode(d, clk, resets=2):
    d.cmd([DAP_CONNECT, 0x00])
    d.cmd([DAP_SWJ_PINS, 0x00, 0x00])
    d.cmd([DAP_SWJ_CLOCK] + list(struct.pack("<I", clk)))
    for _ in range(resets):
        d.cmd([DAP_SWJ_SEQUENCE, 0x40] + [0xFF] * 8)
    r = d.cmd([DAP_TRANSFER, 0x00, 0x0E])
    if len(r) < 2:
        return None
    ack = r[1]
    val = struct.unpack_from("<I", r, 2)[0] if len(r) >= 6 else 0
    return ack, val


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dev", help="探针 USB ID，如 0d28:2040 或 hid:1a86:8019")
    ap.add_argument("--list", action="store_true", help="列出在总线上的 CMSIS-DAP 候选")
    ap.add_argument("--clocks", default="1000000,100000,10000")
    ap.add_argument("--count", type=int, default=40, help="每个时钟率的重复次数")
    args = ap.parse_args()

    if args.list:
        import subprocess
        out = subprocess.run(["lsusb"], stdout=subprocess.PIPE).stdout.decode(errors="replace")
        print("总线上的 USB 设备（找 CMSIS-DAP / DAPLink / 1a86:8019 / 0d28:2040）：")
        for line in out.splitlines():
            if any(k in line for k in ("1a86:80", "0d28:", "1d50:", "1366:", "0483:", "0d28")):
                print("  " + line)
        for n in sorted(os.listdir("/sys/class/hidraw")):
            try:
                with open(f"/sys/class/hidraw/{n}/device/uevent") as f:
                    ids = [l for l in f if l.startswith("HID_ID")]
            except OSError:
                continue
            # /sys/class/hidraw 下的目录名已经带 hidraw 前缀，别再拼一遍
            print(f"  /dev/{n}  " + " ".join(x.strip() for x in ids))
        return

    if not args.dev:
        ap.error("要指定 --dev，或用 --list 看有哪些探针")

    try:
        d = open_probe(args.dev)
    except Exception as e:
        sys.exit(f"打不开 {args.dev}: {e}")

    print(f"参考探针 {d.path}（{d.kind}）")
    ver, txt = describe(d)
    print(f"  DAP_Info 0x04 = {ver.hex(' ') if ver else '(无响应)'}"
          f"  {txt}")
    if not ver:
        d.close()
        sys.exit("探针不应答，这次读数没有意义。")

    clocks = [int(x) for x in args.clocks.split(",")]
    print("\n=== 读 DP IDCODE（请求字节 0x0E）===")
    got_any = False
    for clk in clocks:
        r = read_idcode(d, clk)
        if r is None:
            print(f"  {clk:>8} Hz  探针无响应")
            continue
        ack, val = r
        ok = ack == 0x01
        got_any |= ok
        print(f"  {clk:>8} Hz  ACK={ACK.get(ack, hex(ack))}  IDCODE=0x{val:08X}"
              + ("   <== 读到目标" if ok else ""))

    print(f"\n=== 连续 {args.count} 次 @ {clocks[-1] if clocks else 100000} Hz ===")
    clk = clocks[-1] if clocks else 100000
    d.cmd([DAP_CONNECT, 0x00])
    d.cmd([DAP_SWJ_PINS, 0x00, 0x00])
    d.cmd([DAP_SWJ_CLOCK] + list(struct.pack("<I", clk)))
    d.cmd([DAP_SWJ_SEQUENCE, 0x40] + [0xFF] * 8)
    hist, vals = {}, set()
    for _ in range(args.count):
        r = read_idcode(d, clk, resets=1)
        if r:
            ack, val = r
            hist[ack] = hist.get(ack, 0) + 1
            if ack == 0x01:
                vals.add(val)
    print("  ACK 分布:", {ACK.get(k, hex(k)): v for k, v in hist.items()} or "(无响应)")
    for v in sorted(vals):
        print(f"  IDCODE = 0x{v:08X}  厂商位=0x{v & 0xFFF:03X}  "
              f"器件位=0x{(v >> 12) & 0xFFFF:04X}")

    print()
    if vals:
        print("=> 参考探针读到了目标。线和目标都没问题，问题在探针这一侧。")
    else:
        print("=> 参考探针也读不到目标。")
        print("   先确认那两根 SWD 线现在真的接在这块探针上 —— 线还留在原板上，")
        print("   这个读数没有任何意义。")
    d.cmd([DAP_DISCONNECT, 0x00])
    d.close()


if __name__ == "__main__":
    main()
