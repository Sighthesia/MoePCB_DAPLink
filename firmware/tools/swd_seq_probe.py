#!/usr/bin/env python3
"""SWD 抓取调试：驱动序列 + 读固件自证 + 看 ACK，三样一次跑完。

为什么需要它（AGENTS.md 记的教训）：
- 自研工具的「失败」读数不构成硬件结论。判 ACK 必须能同屏对照固件自证。
- 一次失败的读会污染后续状态，所以**一条用例只读一次，读在最后**。
- `DAP_SWJ_Sequence` 之后 SWD 会失效，而厂商命令（0x80）不经 SWD 传输，
  失效之后照样能问固件 —— 这是唯一能在坏状态里取证的通道。

例子：
    # 只看当前引脚配置和 ACK
    python3 firmware/tools/swd_seq_probe.py

    # 发一次 51 高，看序列后引脚是否被释放
    python3 firmware/tools/swd_seq_probe.py --mode high51

    # 完整线复位，重复 5 次，每轮都读自证
    python3 firmware/tools/swd_seq_probe.py --mode fullreset --reps 5
"""
import argparse
import sys
import time

import usb.core
import usb.util

PKT = 64
USB_VID, USB_PID = 0x1A86, 0x8019

# DAP_SWJ_Sequence(0x12) 的格式是 0x12 | Sequence Bit Count | Sequence Bit Data，
# count 取值 1..256（0 表示 256）。这里都用固件能正确解释的字节。
SEQ_HIGH51 = [0x12, 0x33, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff]  # 51 个高
SEQ_MID16 = [0x12, 0x10, 0x9e, 0xe7]                                  # 16 位
SEQ_LOW8 = [0x12, 0x08, 0x00]                                         # 8 个低

# 厂商命令 SWDIO_DIAG_READ，纯寄存器读，不经 SWD。报告字段见 DAP_vendor.c:165
VENDOR_DIAG_READ = [0x80, 0x01, 0x00, 0x00]
# DAP_Transfer(0x05)：SELECT(0xf0000000) + AP 读 offset 0xC，用来判 SWD 死活
SWD_PROBE = [0x05, 0x00, 0x02, 0x08, 0xf0, 0x00, 0x00, 0x00, 0x0f]

# 厂商命令返回的 nibble 含义（DAP_config.h: DAP_SWD_SLEW_BITS=0x3, 输入上拉=0x8）
NIBBLE = {0x3: "推挽输出", 0x8: "输入+上拉", 0x4: "浮空输入", 0x0: "模拟输入"}


def open_v2():
    dev = usb.core.find(idVendor=USB_VID, idProduct=USB_PID)
    if dev is None:
        sys.exit(f"找不到探针 {USB_VID:04x}:{USB_PID:04x}")
    for cfg in dev:
        for intf in cfg:
            if intf.bInterfaceClass == 0xFF:      # 厂商类接口 = CMSIS-DAP v2
                usb.util.claim_interface(dev, intf)
                out = usb.util.find_descriptor(
                    intf, custom_match=lambda e: e.bEndpointAddress == 0x03)
                inn = usb.util.find_descriptor(
                    intf, custom_match=lambda e: e.bEndpointAddress == 0x84)
                if out and inn:
                    return dev, out, inn
    sys.exit("找不到 v2 厂商类接口")


class Dap:
    def __init__(self):
        self.dev, self.out, self.inn = open_v2()

    def close(self):
        usb.util.dispose_resources(self.dev)

    def cmd(self, pkt, timeout=2.5):
        self.out.write(bytes(pkt) + b"\x00" * (PKT - len(pkt)), PKT)
        try:
            return bytes(self.inn.read(PKT, int(timeout * 1000)))
        except Exception:
            return b""

    def set_clock(self, hz):
        self.cmd([0x11, hz & 0xFF, (hz >> 8) & 0xFF, (hz >> 16) & 0xFF, (hz >> 24) & 0xFF])

    def connect_swd(self):
        self.cmd([0x02, 0x01])

    def diag(self):
        """返回 (SWDIO_nibble, SWCLK_nibble, SWDIO电平, SWCLK电平, ODR)。

        响应实测 15 字节，布局（已在硬件上核对过，2026-10-03）：
            [0]  = 0x80  命令 ID
            [1]  = 0x01  （厂商命令回的长度字节）
            [2]  = SWDIO 的 CFG nibble     <-- 要看的就是这个
            [3]  = SWCLK 的 CFG nibble
            [4]  = SWDIO 实际电平（INDR）
            [5]  = SWCLK 实际电平（INDR）
            [6]  = OUTDR 的 SWDIO 位
            [7..14] = CFGLR / CFGHR / INDR / OUTDR 的低字节
        """
        r = self.cmd(VENDOR_DIAG_READ)
        if len(r) < 7 or r[0] != 0x80:
            return None
        return (r[2], r[3], r[4], r[5], r[6])

    def swd_ack(self):
        r = self.cmd(SWD_PROBE)
        if not r or len(r) < 3 or r[0] != 0x05:
            return None, None
        return r[1], r[2] & 0x07


def show(d, label, with_swd=True):
    dgi = d.diag()
    if dgi is None:
        print(f"  {label:22s} 固件自证无应答")
    else:
        swdio_cfg, swclk_cfg, lvl_dio, lvl_clk, odr = dgi
        print(f"  {label:22s} SWDIO cfg={swdio_cfg:#04x}({NIBBLE.get(swdio_cfg, '?')})"
              f" 电平={lvl_dio}  SWCLK cfg={swclk_cfg:#04x} 电平={lvl_clk}  ODR={odr}")
    if with_swd:
        cnt, ack = d.swd_ack()
        if cnt is None:
            print(f"  {'':22s} SWD 传输异常")
        else:
            print(f"  {'':22s} SWD count={cnt} ACK={ack}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mode", choices=["none", "high51", "low8", "fullreset", "fullreset_low"],
                    default="none", help="要发的序列，默认 none（只读状态）")
    ap.add_argument("--reps", type=int, default=1, help="重复几轮")
    ap.add_argument("--clock", type=int, default=1000,
                    help="SWD 时钟 Hz。抓波形时用 1000 把 51 位序列拉长到约 51 ms")
    ap.add_argument("--gap", type=float, default=0.03, help="每轮之间的空闲秒数")
    args = ap.parse_args()

    seq = {
        "none": [],
        "high51": [SEQ_HIGH51],
        "low8": [SEQ_LOW8],
        "fullreset": [SEQ_HIGH51, SEQ_MID16, SEQ_HIGH51],
        "fullreset_low": [SEQ_HIGH51, SEQ_MID16, SEQ_HIGH51, SEQ_LOW8],
    }[args.mode]

    d = Dap()
    try:
        d.set_clock(args.clock)
        d.connect_swd()
        print(f"已连接，时钟 {args.clock} Hz，序列模式 {args.mode}，{args.reps} 轮\n")
        for i in range(args.reps):
            if i:
                time.sleep(args.gap)
            print(f"--- 第 {i + 1} 轮 ---")
            show(d, "起点")            # 每轮只在这里读一次，之后不再读
            for pkt in seq:
                d.cmd(pkt)
            if seq:
                show(d, f"序列之后({len(seq)} 包)")
    finally:
        d.close()


if __name__ == "__main__":
    main()