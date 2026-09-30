#!/usr/bin/env python3
"""Prove which logic-analyzer channels are actually live, before trusting a capture.

The failure this exists to catch: with nothing clipped on, every FX2 input
reads a constant level and the capture looks like a dead board. A flat capture
cannot tell "the board sent nothing" from "the analyzer is not connected", and
reading it the wrong way is how a good board gets declared broken.

So this watches all channels for a few seconds and prints how many edges each
one sees. Touch a probe to GND and then to 3V3, or clip it on a blinking LED:
that channel's count has to move. A channel whose count never moves is not
measuring anything, no matter what the board is doing.

It deliberately says nothing about SWD, the target or the firmware. It only
answers one question per channel: is this wire connected to this input?

Typical use:

    python3 firmware/tools/chan_liveness.py                 # 8 s per round
    python3 firmware/tools/chan_liveness.py --seconds 20
    python3 firmware/tools/chan_liveness.py --dev fx2lafw:serial=...
"""
import argparse
import re
import subprocess
import sys
import time

LINE = re.compile(r"^(D\d+):((?:[0-9a-fA-F]{2} ?)+)$")


def find_device(explicit):
    if explicit:
        return explicit
    out = subprocess.run(["sigrok-cli", "--scan"], stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL).stdout.decode(errors="replace")
    devs = re.findall(r"(fx2lafw:conn=[0-9.]+)", out)
    if not devs:
        sys.exit("sigrok-cli 看不到 FX2 逻辑分析仪。检查 USB 连接。")
    return devs[0]


def capture(dev, channels, rate, samples):
    out = subprocess.run(
        ["sigrok-cli", "-d", dev, "-C", channels, "-c", f"samplerate={rate}",
         "-O", "hex", "--samples", str(samples)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if out.returncode != 0:
        return None, out.stderr.decode(errors="replace").strip()
    chans = {}
    for line in out.stdout.decode(errors="replace").splitlines():
        m = LINE.match(line.strip())
        if m:
            chans.setdefault(m.group(1), bytearray()).extend(
                bytes.fromhex(m.group(2).replace(" ", "")))
    return chans, None


def edges(buf):
    return sum(1 for i in range(1, len(buf)) if buf[i] != buf[i - 1])


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dev", help="sigrok 设备名。省略则自动扫描 fx2lafw")
    ap.add_argument("--rounds", type=int, default=4, help="采集轮数")
    ap.add_argument("--seconds", type=float, default=2.0, help="每轮间隔秒数")
    ap.add_argument("--rate", default="1M", help="采样率")
    ap.add_argument("--samples", type=int, default=200000, help="每轮样本数")
    args = ap.parse_args()

    dev = find_device(args.dev)
    channels = ",".join(f"D{i}" for i in range(8))
    print(f"设备 {dev}  采样率 {args.rate}  每轮 {args.samples} 样本  "
          f"共 {args.rounds} 轮")
    print("每轮之间去动一下探针：接到 GND、再接到 3V3，对应那一路的跳变数必须变。\n")

    totals = {}
    for r in range(args.rounds):
        chans, err = capture(dev, channels, args.rate, args.samples)
        if chans is None:
            print(f"  第 {r + 1} 轮采集失败: {err}")
            return 2
        row = []
        for name in sorted(chans, key=lambda k: int(k[1:])):
            e = edges(chans[name])
            totals[name] = totals.get(name, 0) + e
            row.append(f"{name}={e}")
        print(f"  第 {r + 1} 轮  " + "  ".join(row), flush=True)
        if r + 1 < args.rounds:
            time.sleep(args.seconds)

    print("\n--- 累计 ---")
    live = []
    for name in sorted(totals, key=lambda k: int(k[1:])):
        print(f"  {name}: {totals[name]} 次跳变")
        if totals[name] > 0:
            live.append(name)

    print()
    if not live:
        print("没有任何一路看到过跳变。")
        print("  * 先确认 GND 夹在地参考上 —— 没共地时所有输入都是浮空的，"
              "读出来全是恒定电平。")
        print("  * 再确认探针真的夹在导线上，不是夹在焊盘旁边没接触到。")
        print("  * 两步都做过还是全平，就换一台仪器再看。")
        print("在通道被证明之前，任何一次恒定电平的采集都不能用来判 SWD 的死活。")
        return 1
    print(f"有信号的通道: {', '.join(live)}")
    print("没信号的通道在接上之前不要写进 --channels：它们只会让判读脚本"
          "把浮空电平当成真信号。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
