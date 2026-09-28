#!/usr/bin/env python3
"""Score a logic-analyzer capture of the SWD self-test images.

The board images this reads are built by `make swd-selftest` and
`make swd-selftest-reimu`; they drive SWD traffic from reset with no USB and
no host, so the only variables left in a "the analyzer shows nothing" session are
the wiring and the analyzer. See firmware/tools/SWD_SELFTEST.md for the bench
procedure this script belongs to.

Typical use:

    # first time, or after moving the analyzer: what does sigrok see?
    python3 firmware/tools/swd_selftest_check.py --list

    # normal run: CH0=SWCLK H1.7, CH1=SWDIO H1.9, CH2=strip data wire
    python3 firmware/tools/swd_selftest_check.py --channels D0,D1,D2

    # when nothing shows up, re-read the verdict as a pin-pair question
    python3 firmware/tools/swd_selftest_check.py --image cirno

The verdict is driven by the control channel, the WS2812 data wire. It shares no
path with SWD, so "control visible, SWD invisible" cannot be an analyzer fault.
"""

import argparse
import shutil
import subprocess
import sys
import time

import numpy as np


# The self-test frame, counted in SWCLK cycles from the first signature bit.
# Must stay in step with the layout comment in firmware/dap/swd_selftest_main.c.
SIGNATURE_BITS = 0xA5A5A5A5
SIGNATURE_LEN = 32
REQUEST_OFFSET = SIGNATURE_LEN
ACK_OFFSET = SIGNATURE_LEN + 8 + 1  # signature, request byte, turnaround clock
DATA_OFFSET = ACK_OFFSET + 3
REQUEST_BITS = "10111101"  # start, APnDP=0 RnW=1 A2=1 A3=1, parity, stop, park

# The control square is the one signal that has to survive a badly configured
# analyzer, so its acceptance band is derived from the sample rate: a half period
# always has to be at least six samples long. The ceiling only needs to rule out
# a probe clamped to a rail. With the firmware's ~1.6 kHz square, an analyzer
# stuck at the 20 kHz default still measures twelve samples per half period.
CTL_MIN_HALF_SAMPLES = 6.0
CTL_MAX_HALF_US = 20000.0
CLK_MIN_US = 2.0
CLK_MAX_US = 200.0

# Below this many samples per SWD clock the capture cannot be trusted to time
# anything, and a perfectly regular synthetic square will still decode cleanly at
# a hopeless rate, which is exactly how a real run turns into false confidence.
# The control channel stays usable far below this, which is the point of having
# it on a separate pin.
MIN_SAMPLES_PER_CLOCK = 8.0
DEFAULT_SWD_CLOCK = 100000


class CaptureError(RuntimeError):
    pass


def run_sigrok(sigrok_args):
    """Run one capture and hand back the raw stdout as bytes."""
    cmd, data = _run(sigrok_args, binary=True)
    return cmd, data


def run_text(sigrok_args):
    """Run one capture and hand back the raw stdout as text."""
    return _run(sigrok_args, binary=False)


def _run(sigrok_args, binary):
    if shutil.which("sigrok-cli") is None:
        raise CaptureError("找不到 sigrok-cli，先安装 sigrok 包。")
    cmd = ["sigrok-cli"] + sigrok_args
    try:
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              timeout=120)
    except subprocess.TimeoutExpired:
        raise CaptureError("sigrok-cli 超时。")
    if proc.returncode != 0 or not proc.stdout:
        detail = proc.stderr.decode(errors="replace").strip()
        raise CaptureError("sigrok-cli 失败：" + (detail or f"退出码 {proc.returncode}"))
    return cmd, (proc.stdout if binary else proc.stdout.decode(errors="replace"))


def sigrok_base(args, rate_text, with_rate=True):
    """The device and channel part of the command line, shared by every call."""
    sigrok_args = []
    if args.dev:
        sigrok_args += ["-d", args.dev, "-D"]
    if args.channels:
        sigrok_args += ["-C", args.channels]
    if args.channel_group:
        sigrok_args += ["-g", args.channel_group]
    if with_rate:
        sigrok_args += ["-c", f"samplerate={rate_text}"]
    sigrok_args += list(args.sigrok_arg)
    return sigrok_args


def list_devices():
    """Print the analyzers sigrok can see, with the channel names to pass in."""
    if shutil.which("sigrok-cli") is None:
        sys.exit("找不到 sigrok-cli，先安装 sigrok 包。")
    print("== sigrok-cli --scan ==", flush=True)
    scan = subprocess.run(["sigrok-cli", "--scan"], stdout=subprocess.PIPE)
    text = scan.stdout.decode(errors="replace")
    print(text, end="", flush=True)

    for line in text.splitlines():
        if " - " not in line or line.startswith("The following"):
            continue
        spec = line.split(" - ", 1)[0].strip()
        if spec == "demo":
            print("\n（demo 是 sigrok 自带的假设备，接上真的逻辑分析仪后忽略它）")
            continue
        print(f"\n== {spec} 的通道名 ==", flush=True)
        show = subprocess.run(["sigrok-cli", "-d", spec, "-D", "--show"],
                              stdout=subprocess.PIPE)
        for row in show.stdout.decode(errors="replace").splitlines():
            if "channel" in row.lower() and ":" in row:
                print(row, flush=True)
    print("\n把通道名填进 --channels，例如 --channels D0,D1,D2", flush=True)


RATE_UNITS = {"k": 1000, "m": 1000000, "g": 1000000000}


def parse_rate(text):
    """Turn sigrok's "4 MHz" into 4000000, and "20 kHz" into 20000."""
    parts = text.replace("Hz", "").strip().split()
    if len(parts) != 2:
        return None
    value, unit = parts
    if not value.replace(".", "", 1).isdigit():
        return None
    return int(float(value) * RATE_UNITS.get(unit[:1].lower(), 1))


def probe_rate(args, rate_text):
    """The rate a capture of this shape actually runs at, in Hz.

    Two wrong answers had to be ruled out. A separate `sigrok-cli --get
    samplerate` opens a fresh device handle and reports the 20 kHz default no
    matter what the capture used, so it cannot be trusted at all. And the hex
    output is the only place that prints the rate the acquisition ran at, so a
    two-line capture of the same shape is what gets asked.
    """
    for with_rate in (True, False):
        sigrok_args = sigrok_base(args, rate_text, with_rate) + ["-O", "hex", "--samples", "8"]
        try:
            _, text = run_text(sigrok_args)
        except CaptureError:
            continue
        for line in text.splitlines():
            if " at " in line and "Hz" in line:
                rate = parse_rate(line.split(" at ", 1)[1])
                if rate:
                    return rate
    return None


def capture(args):
    """Grab one capture. Returns (raw bytes, command line, rate used, rate_ok).

    Two things bite on real hardware and both cost a wrong verdict if ignored.

    fx2lafw refuses samplerate as a start-time option whenever -g is passed, and
    --channel-group defaults to empty because of it: with -g the capture silently
    runs at the 20 kHz default, which cannot resolve a 100 kHz SWD clock and then
    reports "nothing on the pads" with total confidence.

    The same option also fails for a flapping USB link, so a failure is retried
    before any option is given up on. Retrying matters: the device that produced
    this bug failed the identical command intermittently for a minute.
    """
    rate_text = (f"{args.rate // 1000000}M" if args.rate >= 1000000
                 else f"{args.rate // 1000}k")
    rate = args.rate
    attempts = 3
    for attempt in range(attempts):
        cmd_args = sigrok_base(args, rate_text) + ["-O", "binary",
                                                  "--samples", str(args.samples)]
        try:
            cmd, data = run_sigrok(cmd_args)
            return data, cmd, rate, True
        except CaptureError as error:
            if "samplerate" not in str(error):
                raise
            # The option is either genuinely unsupported or the link is flapping.
            # A tiny hex capture tells the two apart: if the device really can do
            # the requested rate, the failure was transient, so keep retrying.
            actual = probe_rate(args, rate_text)
            if actual == args.rate:
                print(f"设置 samplerate 失败但设备支持它（第 {attempt + 1} 次），"
                      f"按链路抖动重试。", flush=True)
                time.sleep(0.5)
                continue
            if actual:
                print(f"警告：设备只能跑 {actual} Hz，不是请求的 {args.rate} Hz。", flush=True)
                print("      时序结论在这个采样率下不可信，先把采样率设对。", flush=True)
                rate = actual
            break
    cmd, data = run_sigrok(sigrok_base(args, rate_text, False) + ["-O", "binary",
                                                               "--samples", str(args.samples)])
    return data, cmd, rate, False


def channel(samples, index):
    return ((samples >> index) & 1).astype(np.uint8)


def edges(signal):
    """Sample indices just after every 0->1 transition."""
    return np.flatnonzero((signal[:-1] == 0) & (signal[1:] == 1)) + 1


def runs(signal):
    """Median high-run and low-run length in samples, as a pair."""
    idx = np.flatnonzero(signal[1:] != signal[:-1]) + 1
    if idx.size == 0:
        return None, None
    bounds = np.concatenate(([0], idx, [signal.size]))
    lengths = np.diff(bounds)
    levels = signal[bounds[:-1]]
    high = lengths[levels == 1]
    low = lengths[levels == 0]
    return (float(np.median(high)) if high.size else None,
            float(np.median(low)) if low.size else None)


def byte_bits(value):
    """Eight wire bits of one byte, in the order the probe shifts them out.

    SWD_Sequence in cmsis_dap/SW_DP.c sends each byte LSB first, so this is not
    a guess. A5 and 5A happen to read the same either way, but keeping the order
    right means changing the firmware signature does not silently break this.
    """
    return [(value >> i) & 1 for i in range(8)]


def find_signature(bits):
    """Bit indices of every A5 5A A5 A5 run in a SWDIO bit string."""
    want = "".join(str(bit) for _ in range(4)
                   for bit in byte_bits((SIGNATURE_BITS >> (8 * (3 - _))) & 0xFF))
    text = "".join("1" if b else "0" for b in bits)
    hits = []
    start = text.find(want)
    while start != -1:
        hits.append(start)
        start = text.find(want, start + 1)
    return hits, want


def decode_frame(bits, start):
    """ACK and IDCODE out of one frame, or None when the capture runs out."""
    def bit(offset):
        index = start + offset
        return None if index >= bits.size else int(bits[index])

    if any(bit(REQUEST_OFFSET + i) is None for i in range(8)):
        return None
    ack_bits = [bit(ACK_OFFSET + i) for i in range(3)]
    if any(b is None for b in ack_bits):
        return None
    # The data phase is one 32-bit word shifted LSB first, so bit i of the
    # register is wire bit i, with no byte boundaries to undo.
    idcode = 0
    for i in range(32):
        value = bit(DATA_OFFSET + i)
        if value is None:
            return None
        idcode |= value << i
    return {
        "ack_bits": ack_bits,
        "ack": ack_bits[0] | (ack_bits[1] << 1) | (ack_bits[2] << 2),
        "request": "".join(str(bit(REQUEST_OFFSET + i)) for i in range(8)),
        "idcode": idcode,
    }


def build_frame(signature=SIGNATURE_BITS, ack=1, idcode=0x2BA01477):
    """One self-test frame as a list of (clock, dio) pairs, LSB clock order.

    The layout is the one firmware/dap/swd_selftest_main.c emits: line reset,
    signature, the DP IDCODE request, one turnaround clock, three ACK clocks,
    32 data bits plus parity, then the driver's back-off clocks.

    Two different shifters are involved and they do not agree, which is worth
    writing down once. The signature goes out through SWD_Sequence, byte by byte,
    LSB first inside each byte. The data phase goes out through SWD_Transfer,
    which shifts the whole 32-bit word LSB first with no byte boundaries.
    """
    pair = [(1, 1)] * 64  # line reset, SWDIO high
    for index in range(4):
        pair += [(1, bit) for bit in byte_bits((signature >> (8 * (3 - index))) & 0xFF)]
    for bit in REQUEST_BITS:  # already in time order
        pair.append((1, int(bit)))
    pair.append((1, 1))  # turnaround clock, DIO already released
    pair += [(1, (ack >> i) & 1) for i in range(3)]
    pair += [(1, (idcode >> i) & 1) for i in range(32)]  # whole word, LSB first
    pair += [(1, 1)] * 33  # parity plus back-off clocks
    return pair


def simulate(kind, rate, sample_count):
    """A capture made of nothing but numbers, for checking this script itself.

    It is the third failure domain the bench test has to separate: a capture can
    come back empty because the analyzer is misconfigured, and the analysis of a
    good capture can still be wrong here. Feeding a synthetic frame through the
    same code path settles the second one without any hardware.
    """
    clk_hz = 100000
    half_us = 100  # SWD_SELFTEST_CTL_US in the firmware
    frame = build_frame(ack=7 if kind == "no-target" else 1)
    per_clock = max(2, rate // clk_hz)
    idle = int(rate * half_us / 1e6)
    raw = bytearray()
    ctl = 1
    while len(raw) < sample_count:
        for frame_clk, frame_dio in frame:
            for step in range(per_clock):
                if kind in ("flat", "no-swd"):
                    clk = dio = 0
                else:
                    high = step >= per_clock // 2
                    clk = frame_clk if high else 0
                    # clk-only is the case where the clock pin works but the data
                    # pin is stuck high, which is what an unconfigured DIO looks
                    # like to the analyzer.
                    dio = 1 if kind == "clk-only" else (frame_dio if high else 1)
                raw.append(clk | (dio << 1) | (0 if kind == "flat" else ctl << 2))
        # Between two frames the firmware toggles the control pin, leaves SWCLK
        # low and SWDIO high, and waits out the delay. So a control half period
        # is one frame plus that delay.
        ctl ^= 1
        for _ in range(idle):
            raw.append(0 if kind == "flat" else 2 | (ctl << 2))
    return bytes(raw[:sample_count])


def score(raw, args, cmd=None, rate=None):
    rate = rate or args.rate
    if len(raw) != args.samples:
        # A stray text header would show up here. Keep the tail, which is where
        # the sample stream is, and say so rather than silently shifting data.
        print(f"注意：拿到 {len(raw)} 字节而不是 {args.samples}，按尾部数据处理。")
        raw = raw[-args.samples:] if len(raw) > args.samples else raw

    print(f"采样率 {rate} Hz，样本 {len(raw)}，通道 {args.channels or '(sigrok 默认)'}")
    if cmd:
        print("命令 " + " ".join(cmd), flush=True)
    if not len(raw):
        return {}

    samples = np.frombuffer(raw, dtype=np.uint8)
    result = {
        "cmd": cmd,
        "rate": rate,
        "clk_index": args.clk,
        "dio_index": args.dio,
        "ctl_index": args.ctl,
        "frames": [],
        "hits": [],
    }

    # --- control channel: the analyzer-side proof of life --------------------
    if args.ctl >= 0:
        ctl = channel(samples, args.ctl)
        ctl_high, ctl_low = runs(ctl)
        result["ctl_edges"] = int(edges(ctl).size)
        if ctl_high and ctl_low:
            half_us = 1e6 * (ctl_high + ctl_low) / 2 / rate
            half_samples = (ctl_high + ctl_low) / 2
            result["ctl_half_us"] = half_us
            result["ctl_half_samples"] = half_samples
            result["ctl_ok"] = (half_samples >= CTL_MIN_HALF_SAMPLES
                                and half_us <= CTL_MAX_HALF_US)
        else:
            result["ctl_half_us"] = None
            result["ctl_half_samples"] = None
            result["ctl_ok"] = False

    # --- SWD channel: clock, then the signature ------------------------------
    clk = channel(samples, args.clk)
    dio = channel(samples, args.dio)
    clk_edges = edges(clk)
    result["clk_edges"] = int(clk_edges.size)
    if clk_edges.size > 4:
        result["clk_us"] = float(np.median(np.diff(clk_edges)) / rate * 1e6)
        result["clk_ok"] = CLK_MIN_US <= result["clk_us"] <= CLK_MAX_US
    else:
        result["clk_us"] = None
        result["clk_ok"] = False
    result["samples_per_clock"] = rate / float(args.swd_clock)
    result["timing_ok"] = result["samples_per_clock"] >= MIN_SAMPLES_PER_CLOCK

    bits = dio[clk_edges] if clk_edges.size else np.zeros(0, dtype=np.uint8)
    hits, want = find_signature(bits)
    result["signature"] = want
    result["hits"] = hits
    for start in hits:
        frame = decode_frame(bits, start)
        if frame:
            result["frames"].append(frame)
    return result


def analyse(args):
    raw, cmd, rate, rate_ok = capture(args)
    return score(raw, args, cmd, rate), raw


def fmt_us(value):
    if not value:
        return "无"
    if value >= 1000:
        return f"{value / 1000:.2f} ms"
    return f"{value:.1f} us"


def describe(result):
    if not result:
        print("\n--- 观测 ---\n一帧数据都没拿到。")
        return
    print("\n--- 观测 ---")
    if result.get("ctl_index", -1) >= 0:
        half = result.get("ctl_half_samples")
        print(f"控制线 CH{result['ctl_index']}: {result['ctl_edges']} 个上升沿，"
              f"半周期中位数 {fmt_us(result.get('ctl_half_us'))}"
              + (f"（{half:.0f} 样本）" if half else ""))
    print(f"SWCLK   CH{result['clk_index']}: {result['clk_edges']} 个上升沿，"
          f"周期中位数 {fmt_us(result.get('clk_us'))}")
    if not result.get("timing_ok", True):
        print(f"  ！每个 SWD 时钟只有 {result['samples_per_clock']:.1f} 个样本"
              f"（需要 {MIN_SAMPLES_PER_CLOCK:.0f}），下面的时序结论不可信")
    if result["hits"]:
        print(f"签名 {result['signature']} 命中 {len(result['hits'])} 次")
    else:
        print(f"签名 {result['signature']} 一次都没出现")
    for index, frame in enumerate(result["frames"][:3], start=1):
        request_ok = "对" if frame["request"] == REQUEST_BITS else "不对"
        ack_text = f"0b{frame['ack']:03b}"
        if frame["ack"] == 1:
            ack_text += " 目标应答"
        elif frame["ack"] == 7:
            ack_text += " 无目标"
        print(f"  帧{index}: 请求位 {frame['request']}（应为 {REQUEST_BITS}，{request_ok}），"
              f"ACK {ack_text}，IDCODE 0x{frame['idcode']:08x}")
    if len(result["frames"]) > 3:
        print(f"  ... 还有 {len(result['frames']) - 3} 帧")
    elif result["hits"] and not result["frames"]:
        print("  签名后面没有完整的帧，采样率可能刚好不够。")


def verdict(result, args):
    print("\n--- 结论 ---")
    if not result:
        print("没采到数据，先用 --list 确认设备和通道名。")
        return

    ctl = result.get("ctl_ok")
    hits = result["hits"]
    if result.get("ctl_index", -1) >= 0 and not ctl:
        print("逻辑分析仪这一侧没通：控制线看不到方波。SWD 上什么都看不到也不能说明板子有问题。")
        print("按这个顺序排：采样率太低（--rate 1M 起）/ 探针没接到灯带数据线 /")
        print("地线没和板子共地 / 板子没在跑自检固件（此时灯带应该常亮一个颜色）。")
        return
    if ctl:
        print("控制线正常：采样率、通道选择、探针和地线都是好的。")

    if not result.get("timing_ok", True):
        # The control verdict stands, and that is the useful part: it clears the
        # analyzer. Everything past this point is a statement about timing that
        # this capture cannot support, so stop here instead of guessing.
        print(f"但采样率只能给每个 SWD 时钟 {result['samples_per_clock']:.1f} 个样本，"
              f"至少要 {MIN_SAMPLES_PER_CLOCK:.0f} 个。")
        print("仪器这一侧已经排除了，SWD 那边请用 --rate 1M 以上重测一次再下结论。")
        return

    if result["clk_ok"] and hits and result["frames"]:
        print("SWD 通路正常：MCU 到 H1.7/H1.9 这一段是通的。")
        ack = result["frames"][0]["ack"]
        if ack == 1:
            print("ACK 0b001：目标在应答，探针到目标整条链路都通。")
        elif ack == 7:
            print("ACK 0b111：线上有上拉但没人应答，问题在目标一侧：")
            print("  目标没上电 / SWDIO 到目标那半段没接 / 目标没进调试状态。")
        else:
            print(f"ACK 0b{ack:03b}：不是有效应答，有效的只有 0b001。")
        return

    if result["clk_ok"] and hits:
        print("签名出现了但帧不完整，采样率不够。加大 --rate 或 --samples。")
        return

    if ctl and not result["clk_ok"]:
        print("SWCLK 上没有成形波形，但控制线是好的 => 逻辑分析仪程序没问题，")
        print("问题在 SWD 通路：MCU 配的那对引脚没接到 H1.7，或者 R10 / 焊盘那一段断了。")
        if args.image == "reimu":
            print("当前烧的是 swd-selftest-reimu（PA5/PA7），那是 reimu 分支的引脚对。")
            print("改烧 swd-selftest（PB13/PB15，本板实测的那一对）再测一次：")
            print("  make -C firmware SDK_DIR=../vendor/ch32v20x "
                  "CROSS_COMPILE=<prefix> swd-selftest")
        elif args.image == "cirno":
            print("当前烧的是 swd-selftest（PB13/PB15），本板实测通的那一对。")
            print("这一版仍没有波形的话，SWCLK 那一路（R10 / H1.7）是断的。")
        return

    if result["clk_ok"] and not hits and ctl:
        print("时钟是好的，但 DIO 上找不到签名 => 不是采样率问题，DIO 那一路有问题：")
        print("  SWDIO 没被配成输出 / R12 或 H1.9 那一段断了 / 探针夹错点 / DIO 短到地。")
        return

    if ctl:
        print("控制线有活动但 SWCLK 不成形：采样率不够，或者探针没夹在 H1.7 上。")
        return
    print("无法判定：控制线没接（--ctl -1）时缺少对照信号。")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--list", action="store_true",
                        help="只列出 sigrok 看到的设备和通道名")
    parser.add_argument("--simulate",
                        choices=["target", "no-target", "no-swd", "clk-only", "flat"],
                        help="不连硬件，用合成波形检查本脚本的分析链路")
    parser.add_argument("--dev", help="sigrok 设备名，例如 generic:xxx 或 driver:serial")
    parser.add_argument("--channels", default="D0,D1,D2",
                        help="按 CH0,CH1,CH2 顺序给出的通道名列表")
    parser.add_argument("--channel-group", default="",
                        help="sigrok 通道组名。默认空：fx2lafw 只要看到 -g 就拒绝 "
                             "samplerate 起始项，采集会悄悄退回 20 kHz 默认值")
    parser.add_argument("--clk", type=int, default=0, help="SWCLK 在通道列表里的下标")
    parser.add_argument("--dio", type=int, default=1, help="SWDIO 在通道列表里的下标")
    parser.add_argument("--ctl", type=int, default=2,
                        help="灯带数据线在通道列表里的下标，给 -1 关掉这项检查")
    parser.add_argument("--rate", type=int, default=1000000, help="采样率 Hz")
    parser.add_argument("--samples", type=int, default=500000, help="采样点数")
    parser.add_argument("--swd-clock", type=int, default=DEFAULT_SWD_CLOCK,
                        help="自检固件的 SWD 时钟 Hz，用来判断采样率够不够（对应 SWDCLOCK）")
    parser.add_argument("--image", choices=["cirno", "reimu"],
                        help="当前烧的是哪一版自检固件，只影响结论提示")
    parser.add_argument("--keep", help="把采集到的原始字节存到这个文件")
    parser.add_argument("--sigrok-arg", action="append", default=[],
                        help="额外传给 sigrok-cli 的参数，可重复")
    args = parser.parse_args()

    if args.list:
        list_devices()
        return
    if args.samples < 1000 or args.rate < 1000:
        sys.exit("--samples 和 --rate 至少要 1000。")
    if max(args.clk, args.dio, args.ctl) > 7:
        sys.exit("通道下标不能超过 7。")

    if args.simulate:
        print(f"合成波形：{args.simulate}（不接硬件，只检查本脚本的分析链路）")
        result = score(simulate(args.simulate, args.rate, args.samples), args)
        raw = b""
    else:
        try:
            result, raw = analyse(args)
        except CaptureError as error:
            sys.exit(str(error))

    if args.keep:
        with open(args.keep, "wb") as handle:
            handle.write(raw)
    describe(result)
    verdict(result, args)


if __name__ == "__main__":
    main()
