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
    """按 USB ID 找 hidraw 节点。

    /sys/class/hidraw/*/device/uevent 里的 HID_ID 形如
    HID_ID=0003:0000FAED:00004870 —— 总线号和 VID/PID 都是零填充到 4 个十六进制位
    （FAED 会写成 0000FAED）。按 4 位字面量去 grep 是匹配不上的，所以这里解析出
    字段再按整数比。
    """
    for n in sorted(os.listdir("/sys/class/hidraw")):
        uevent = f"/sys/class/hidraw/{n}/device/uevent"
        try:
            with open(uevent) as f:
                lines = f.read().splitlines()
        except OSError:
            continue
        for line in lines:
            if not line.startswith("HID_ID="):
                continue
            fields = line[len("HID_ID="):].split(":")
            if len(fields) != 3:
                continue
            try:
                _, hvid, hpid = (int(x, 16) for x in fields)
            except ValueError:
                continue
            if hvid == vid and hpid == pid:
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
    # DAP_Connect 的 Port：0 = JTAG，**1 = SWD**。传 0 会让固件切到 JTAG 模式，
    # PORT_SWD_SETUP() 不执行，SWD 引脚停在复位态的输入上——线上什么都看不到，
    # 而 DAP_Transfer 照样回一个长度正确的应答，ACK 恒 0b111。
    # 那种"读数"和没接探针完全一样，不能当成对照结果。
    d.cmd([DAP_CONNECT, 0x01])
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


def read_via_pyocd(clock_list, serial=None):
    """用 pyocd 读：它懂标准 CMSIS-DAP 的全部细节，不用逆向任何探针。

    Horco 那块（faed:4870）就是标准 v2，接口是厂商类批量端点、协议遵循规范，
    只有 pyocd 能直接驱动。手写封包只对 XRUSB 那种非标探针才必要。

    serial 用唯一 ID 指定探针。**不要用 get_all_connected_probes()[0]** ——
    枚举顺序不固定，会挑到另一块探针，而两根 SWD 线只接在其中一块上，
    驱动错的那块等于什么都没发，还很容易被误读成"探针有问题"。
    """
    try:
        from pyocd.core.helpers import ConnectHelper
    except ImportError:
        print("  没装 pyocd")
        return None
    try:
        session = ConnectHelper.session_with_chosen_probe(
            return_first=True, target_override='cortex_m', unique_id=serial)
    except Exception as e:
        print(f"  pyocd 打不开探针: {type(e).__name__}: {e}")
        return None
    with session:
        session.open()
        dp = session.target.dp
        print(f"  探针 {session.probe.description}  唯一ID {session.probe.unique_id}")
        results = {}
        for hz in clock_list:
            try:
                dp.disconnect()
                dp.connect()
                dp.set_clock(hz)
                val = dp.dpidr.idr
            except Exception as e:
                print(f"  {hz:>8} Hz  失败: {type(e).__name__}")
                results[hz] = None
                continue
            bad = val in (0, 0xFFFFFFFF)
            print(f"  {hz:>8} Hz  IDCODE=0x{val:08X}   "
                  + ("<== 读不到" if bad
                     else f"<== 读到了  厂商位=0x{val & 0xFFF:03X} "
                          f"器件位=0x{(val >> 12) & 0xFFFF:04X}"))
            results[hz] = val
        dp.disconnect()
    return results


def read_raw(d, clock_list):
    """直接打 DAP 命令，用于 pyocd 摸不到的探针（比如非标的 XRUSB）。"""
    print(f"  直接命令通道 {d.path}（{d.kind}）")
    good = 0
    for hz in clock_list:
        r = read_idcode(d, hz)
        if r is None:
            print(f"  {hz:>8} Hz  探针无响应")
            continue
        ack, val = r
        ok = ack == 0x01
        good += ok
        print(f"  {hz:>8} Hz  ACK={ACK.get(ack, hex(ack))}  IDCODE=0x{val:08X}"
              + ("   <== 读到了" if ok else ""))
    d.cmd([DAP_DISCONNECT, 0x00])
    return good


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dev", help="探针 USB ID，如 0d28:2040 或 hid:1a86:8019。"
                                   "省略则走 pyocd 自动挑探针")
    ap.add_argument("--list", action="store_true", help="列出总线上的 CMSIS-DAP 候选")
    ap.add_argument("--clocks", default="1000000,100000,10000")
    ap.add_argument("--raw", action="store_true", help="不用 pyocd，直接打 DAP 命令")
    ap.add_argument("--serial", help="pyocd 唯一 ID，用来指定用哪块探针，"
                                     "如 700414658431(Horco) / 0123456789(本板)")
    args = ap.parse_args()

    if args.list:
        import subprocess
        out = subprocess.run(["lsusb"], stdout=subprocess.PIPE).stdout.decode(errors="replace")
        print("总线上的 USB 设备：")
        for line in out.splitlines():
            if any(k in line for k in ("1a86:80", "0d28:", "1d50:", "1366:", "0483:",
                                       "faed:", "ceba:")):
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

    clocks = [int(x) for x in args.clocks.split(",")]

    if not args.dev or args.raw:
        print("=== 用 pyocd 读（标准 CMSIS-DAP 探针走这条）===")
        r = read_via_pyocd(clocks, args.serial)
        if r is not None:
            ok = [v for v in r.values() if v and v != 0xFFFFFFFF]
            print()
            print("=> 参考探针读到了目标。线和目标都没问题，问题在探针这一侧。"
                  if ok else "=> 参考探针没读到目标。")
            if not ok:
                print("   先确认 SWD 线真的接在这块探针上 —— 线还留在另一块板上，"
                      "这个读数没有任何意义。")
            return
        if not args.dev:
            sys.exit("pyocd 这条路走不通，用 --dev 指定 USB ID 再试直接命令通道")

    print(f"\n=== 用 {args.dev} 直接打 DAP 命令 ===")
    try:
        d = open_probe(args.dev)
    except Exception as e:
        sys.exit(f"打不开 {args.dev}: {e}")
    ver, txt = describe(d)
    print(f"探针 {d.path}（{d.kind}）")
    print(f"  DAP_Info 0x04 = {ver.hex(' ') if ver else '(无响应)'}  {txt}")
    if not ver:
        d.close()
        sys.exit("探针不应答，这次读数没有意义。")
    read_raw(d, clocks)
    d.close()


if __name__ == "__main__":
    main()
