#!/usr/bin/env python3
"""Decode a SWD frame from a two-channel scope capture of SWCLK + SWDIO.

The point of this script is to answer one question: **on the wire, does the
frame look the way a target should accept?** Everything upstream of the
instrument has already been checked byte for byte -- the request byte on the
target's own pad is 10111101, the clock is 11.06 kHz when 10 kHz is asked for,
the 1/4/1 bit gaps are correct. What was never read is the pair of traces
together, at the target, while a transaction was actually running.

So this takes C1 = SWCLK and C2 = SWDIO from the same acquisition, finds the
bit boundaries from the clock's rising edges, and reports what SWDIO was doing
at each one. A frame that the target answers looks like this:

    64 clocks  SWDIO high     line reset
     8 clocks  request byte   10111101 for a DP IDCODE read (0x0E)
     1 clock   turnaround     SWDIO released, target takes the bus
     3 clocks  ACK            100 = ACK, 111 = no target
    33 clocks  data + parity
    32 clocks  back-off

Only the ACK window can distinguish "the target answered" from "the target
never spoke", and that is the distinction 0b111 has never been able to make on
its own. ACK 0b001 has bit 0 low, so a working transaction shows at least one
falling edge in the three clocks right after the request; a silent line shows
none.

Capture requirements, each of them learned the hard way:

* Trigger mode **SINGLE** with the timebase at **1 ms/div**. A SWD transaction
  at 100 kHz lasts about a millisecond, so a narrower window can miss the whole
  thing and return a flat line that looks exactly like a dead channel. Do not
  use AUTO for this: AUTO is right for a static level, wrong for a burst.
* Both channels from the **same** acquisition, so the traces share a timebase.
* `restore_trmd=false` on the scope read, and set the trigger back to what you
  want afterwards -- the reader otherwise leaves the scope in SINGLE with a 0 V
  threshold, which silently returns well-formed but empty CSVs.

Usage:

    python3 swd_frame_decode.py clk.csv dio.csv [--edge-threshold 1.6]
"""

import argparse
import csv
import gzip
import statistics
import sys

# SWD request byte bits, as they go out on the wire, LSB first (ADIv5).
#   0: start (1)   1: APnDP   2: RnW   3: A2   4: A3
#   5: parity      6: stop (0)            7: park (1)
REQUEST_BITS = {
    0x00: "10111101",  # DP write, A2A3=00 (DP_ABORT / DP_CTRL/STAT write)
    0x0E: "10111101",  # DP read,  A2A3=11 (DPIDR read)
    0x02: "10011101",  # DP write, A2A3=10
    0x0C: "10101101",  # DP read,  A2A3=10
    0x0A: "11011101",  # AP read,  A2A3=10
}

ACK_MEANING = {
    0b000: "FAULT-or-no-response (0b000 is not a defined ACK)",
    0b001: "ACK, no data transferred",
    0b010: "WAIT",
    0b100: "FAULT",
    0b111: "no response: the line was never driven low",
}


def load(path):
    """Return (times, volts) from a scope CSV exported by the SDS tool.

    Accepts .gz so the samples in samples/ can stay compressed."""
    t, v = [], []
    opener = gzip.open if path.endswith(".gz") else open
    with opener(path, "rt") as handle:
        for row in csv.reader(handle):
            try:
                t.append(float(row[0]))
                v.append(float(row[1]))
            except (ValueError, IndexError):
                continue
    if len(t) < 2:
        raise SystemExit(f"{path}: 只有 {len(t)} 个点，不是有效帧")
    return t, v


def edges(times, volts, threshold):
    """Index of every sample that crosses `threshold`."""
    out = []
    for i in range(1, len(volts)):
        if (volts[i - 1] >= threshold) != (volts[i] >= threshold):
            out.append(i)
    return out


def sample_at(times, volts, when, window_s):
    """Median volts over a short window, so a single noisy sample cannot
    decide a bit. The window is a fraction of a bit period at worst."""
    lo = 0
    hi = len(times) - 1
    while lo <= hi:                      # bisect for the first sample >= when
        mid = (lo + hi) // 2
        if times[mid] < when:
            lo = mid + 1
        else:
            hi = mid - 1
    start = lo
    picked = []
    for i in range(start, min(start + 64, len(volts))):
        if times[i] > when + window_s:
            break
        picked.append(volts[i])
    if not picked:
        picked = volts[start:start + 8] if start < len(volts) else [0.0]
    return statistics.median(picked)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("clk", help="C1 CSV: SWCLK")
    ap.add_argument("dio", help="C2 CSV: SWDIO")
    ap.add_argument("--edge-threshold", type=float, default=1.6)
    ap.add_argument("--skip", type=int, default=0,
                    help="start at the Nth rising clock edge (0 = first)")
    ap.add_argument("--bits", type=int, default=0,
                    help="how many clocks to report (0 = all)")
    args = ap.parse_args()

    ct, cv = load(args.clk)
    dt, dv = load(args.dio)
    thr = args.edge_threshold

    clk = edges(ct, cv, thr)
    rising = []
    for a, b in zip(clk, clk[1:]):
        if cv[a] < thr and cv[b] >= thr:
            rising.append(b)

    print(f"C1 SWCLK : {len(cv)} 点  {min(cv):.2f} .. {max(cv):.2f} V  "
          f"{len(clk)} 次跨阈")
    print(f"C2 SWDIO : {len(dv)} 点  {min(dv):.2f} .. {max(dv):.2f} V  "
          f"{len(edges(dt, dv, thr))} 次跨阈")
    if len(rising) < 2:
        print("\nC1 上找不到时钟边沿。这一帧没有 SWD 活动，"
              "不要把它读成「目标不应答」——先确认触发和时间窗。")
        return 1

    if len(ct) != len(dt):
        # Different point counts mean the two channels were decimated
        # differently, so their sample grids do not line up. Bit offsets are
        # then derived from C1 alone and C2 is only sampled by timestamp, which
        # is good enough for "is there a low pulse here" but not for a byte.
        print(f"\n注意：两路点数不同（{len(ct)} vs {len(dt)}），抽样密度不一样。"
              f"位时刻以 C1 为准，C2 按时间戳采样——"
              f"可以判断某处有没有低脉冲，不适合逐位还原字节。")

    # A rising edge to the next rising edge is a whole clock period, not half of
    # one. Getting this wrong halves every bit offset, which is what made the
    # first run of this script report a request byte of 11111111.
    deltas = [ct[b] - ct[a] for a, b in zip(rising, rising[1:])]
    period = statistics.median(deltas)
    half = period / 2
    print(f"\n时钟：{len(rising)} 个上升沿  周期 {period*1e6:.3f} us  "
          f"→ 约 {1/period/1e3:.1f} kHz"
          + ("  （请求 100 kHz：边沿数多于时钟数是因为线复位阶段"
             "多出一组跳变）" if abs(1/period - 1e5) < 3e4 else ""))

    sample_window = max(period * 0.15, 1e-9)
    start = args.skip if args.skip else 0
    limit = args.bits if args.bits else len(rising) - start

    print(f"\n从第 {start} 个上升沿开始，SWDIO 在每个时钟下降沿的取值：")
    print("  沿   相对时间(us)   SWDIO   注释")
    bits = []
    for n in range(start, min(start + limit, len(rising) - 1)):
        when = ct[rising[n]] + half          # sample in the low phase
        level = sample_at(dt, dv, when, sample_window)
        bit = 1 if level >= thr else 0
        bits.append(bit)
        rel = (ct[rising[n]] - ct[rising[start]]) * 1e6
        note = ""
        if 64 <= n - start < 72:
            req = "".join(str(b) for b in bits[64:72])
            note = f"请求字节 {req}"
            if req in REQUEST_BITS:
                note += f"（{req} = 请求值 0x{0x0E:02X} 的线上形状）"
        if 72 <= n - start < 73:
            note = "turnaround，探针放开 SWDIO"
        if 73 <= n - start < 76:
            note = "ACK 位 0"
        if 76 <= n - start < 79:
            note = "ACK 位 1"
        if 79 <= n - start < 82:
            note = "ACK 位 2"
        print(f"  {n - start:3d}  {rel:11.2f}      {bit}      {note}")

    if len(bits) >= 72:
        request = "".join(str(b) for b in bits[64:72])
        print(f"\n线上的请求字节：{request}")
        if len(request) == 8 and request in REQUEST_BITS:
            print("  与 DP 读请求 0x0E 的线上形状一致")
        elif set(request) == {"1"}:
            print("  全 1：这不像请求字节。要么采样点没对上请求窗口，"
                  "要么 SWDIO 上根本没有数据。")
    else:
        print("\n这一帧还没走完 72 拍。抓取起点落在事务中段，"
              "用 --skip 往前挪，或加长 OpenOCD 的读命令。")

    # The ACK window is the one place where "answered" and "silent" look
    # different, so report it even when the byte decode above is unusable.
    if len(bits) >= 76:
        ack = bits[72:75]
        value = ack[0] | (ack[1] << 1) | (ack[2] << 2)
        print(f"ACK 三位：{''.join(str(b) for b in ack)} = 0b{value:03b}"
              f"  —— {ACK_MEANING.get(value, '未定义')}")
        if value == 0b111:
            print("\n注意：0b111 是「线从没被拉低」。如果这一笔事务**本该成功**，"
                  "那多半是 SWDIO 测点没落在数据线上——成功的应答必然有一个低脉冲。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
