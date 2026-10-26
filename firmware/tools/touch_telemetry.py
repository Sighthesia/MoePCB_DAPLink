#!/usr/bin/env python3
"""touch_telemetry.py - read the touch numbers off the board instead of the LEDs.

The board image is firmware/build/cirno_touch_telemetry.bin (make target
touch-telemetry). It streams one ASCII line per touch poll over the CDC-ACM
port of the composite device:

    # cirno-touch-telemetry 2 cfg=thr=200/200/120 st=1/1/7 chg=200/200/800 smp=20 iso=0
    D,<ms>,<raw0>,<raw1>,<raw2>,<base0>,<base1>,<base2>,<d0>,<d1>,<d2>,<act>,<lock>

Pads are skirt, chest, head (touch_input.h). delta = raw - baseline.

Format revisions: the header carries the revision, and it is the payload that
decides, not this docstring. Revision 1 ends at <act>; revision 2 appends
<lock> (Touch_Input_Locked(), 0/1 -- the PB8 key muted the pads' actions). Both
are accepted: the lock column is optional here, and a v1 stream simply has none.

This script runs a two-phase capture -- pads untouched, then one pad held --
and reports the numbers a threshold is actually fitted to: the noise floor of
the untouched pad, the median/maximum while pressed, and how much the other two
pads move during that press (which is what the arbitration rule compares).

What it cannot tell you
-----------------------
Absorber type, contact area and finger moisture all change the reading. The
numbers are only comparable between runs of the same board, same config line in
the header, and roughly the same press. The config header is printed with every
report for exactly that reason.

Usage:
    touch_telemetry.py                       # auto-pick the 1a86:8019 probe
    touch_telemetry.py --pad head --csv /tmp/head.csv
    touch_telemetry.py --still 8 --press 8
"""

import argparse
import glob
import os
import select
import statistics
import sys
import termios
import time

OUR_VID = "1a86"
OUR_PID = "8019"

PAD_NAMES = ("skirt", "chest", "head")
PAD_HUES = ("蓝", "红", "绿")

# Wire format, one column per field after the leading "D":
#   ms, raw[3], baseline[3], delta[3], act    -- revision 1
#   ms, raw[3], baseline[3], delta[3], act, lock  -- revision 2
# The revision is declared in the header, but the field count is what the parser
# goes by: a header can be missed (the first one is printed before the host may
# be reading) while a line's shape cannot lie about itself.
ROW_FIELDS_V1 = 12  # D + 11
ROW_FIELDS_V2 = 13  # D + 12


def parse_sample(line):
    """Parse one 'D,' telemetry line into a row list, or None if malformed.

    Rows stay in wire order so the column constants below keep their meaning;
    revision 1 rows simply lack the trailing lock element.
    """
    fields = line.split(",")
    if len(fields) not in (ROW_FIELDS_V1, ROW_FIELDS_V2):
        return None
    try:
        return [int(v) for v in fields[1:]]
    except ValueError:
        return None


def lock_state(row):
    """The lock column, or None on a revision 1 stream that has no column.

    None is not 0: an old firmware cannot be said to be unlocked.
    """
    return row[ROW_LOCK] if len(row) > ROW_LOCK else None


def _usb_identity(sysfs_start):
    """Walk up from a sysfs node to the USB device that owns it.

    Returns (vendor, product, serial) or None.
    """
    node = os.path.realpath(sysfs_start)
    while node and node != "/":
        vid = os.path.join(node, "idVendor")
        if os.path.exists(vid):
            product = os.path.join(node, "idProduct")
            serial = ""
            if not os.path.exists(product):
                return None
            with open(vid) as fh:
                v = fh.read().strip()
            with open(product) as fh:
                p = fh.read().strip()
            spath = os.path.join(node, "serial")
            if os.path.exists(spath):
                with open(spath) as fh:
                    serial = fh.read().strip()
            return v, p, serial
        node = os.path.dirname(node)
    return None


def find_probe_device():
    """Return (tty_path, serial) for our 1a86:8019 device, or raise.

    Never takes the first /dev/ttyACM*. The Horco benchmark unit also exposes a
    CDC port, and a mis-picked port reads as "the firmware sends nothing".
    """
    seen = []
    for tty_path in sorted(glob.glob("/dev/ttyACM*")):
        node = os.path.join("/sys/class/tty", os.path.basename(tty_path), "device")
        ident = _usb_identity(node)
        if ident is None:
            seen.append((tty_path, "无法解析 USB 祖先"))
            continue
        v, p, serial = ident
        if v == OUR_VID and p == OUR_PID:
            return tty_path, serial
        seen.append((tty_path, "%s:%s serial=%s" % (v, p, serial or "?")))

    detail = "\n  ".join("%s -> %s" % (t, d) for t, d in seen) or "(系统里没有 ttyACM 节点)"
    raise SystemExit(
        "没有找到 %s:%s 的串口节点。当前 /dev/ttyACM* 的归属：\n  %s\n"
        "  本镜像只有刷成 cirno_touch_telemetry.bin 才会出现这个串口。"
        % (OUR_VID, OUR_PID, detail)
    )


def configure(fd):
    """Raw, no echo, non-blocking. Baud is irrelevant on CDC-ACM but the tty
    layer still wants a valid speed."""
    attrs = termios.tcgetattr(fd)
    iflag, oflag, cflag, lflag, ispeed, ospeed, cc = attrs
    iflag = 0
    oflag = 0
    lflag = 0
    cflag &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB | termios.CRTSCTS)
    cflag |= termios.CS8 | termios.CLOCAL | termios.CREAD
    ispeed = ospeed = getattr(termios, "B115200")
    cc = list(cc)
    cc[termios.VMIN] = 0
    cc[termios.VTIME] = 1
    termios.tcsetattr(fd, termios.TCSANOW,
                      [iflag, oflag, cflag, lflag, ispeed, ospeed, cc])
    termios.tcflush(fd, termios.TCIOFLUSH)


class Reader:
    """Line reader over the non-blocking tty, with the byte buffer kept here."""

    def __init__(self, fd):
        self.fd = fd
        self.buf = bytearray()
        self.header = None
        self.dropped = 0

    def _pump(self, timeout):
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            return False
        try:
            chunk = os.read(self.fd, 4096)
        except OSError:
            return False
        if not chunk:
            return False
        self.buf += chunk
        return True

    def lines(self, timeout=0.2):
        """Yield complete lines; empty list when the timeout expires."""
        self._pump(timeout)
        out = []
        while True:
            nl = self.buf.find(b"\n")
            if nl < 0:
                break
            raw = bytes(self.buf[:nl]).rstrip(b"\r")
            del self.buf[:nl + 1]
            line = raw.decode("ascii", "replace")
            if line.startswith("#"):
                if "cirno-touch-telemetry" in line:
                    self.header = line
                out.append(("header", line))
            elif line.startswith("D,"):
                values = parse_sample(line)
                if values is None:
                    self.dropped += 1
                    continue
                out.append(("sample", values))
            else:
                self.dropped += 1
        return out


def collect(reader, seconds, on_sample=None):
    """Collect samples for `seconds`; each row is one telemetry payload list
    ([ms, r0,r1,r2, b0,b1,b2, d0,d1,d2, act])."""
    deadline = time.time() + seconds
    samples = []
    while time.time() < deadline:
        for kind, payload in reader.lines(timeout=0.2):
            if kind == "sample":
                samples.append(payload)
                if on_sample is not None:
                    on_sample(payload)
    return samples


# Row layout (touch_telemetry_main.c): ms, raw[3], baseline[3], delta[3], act,
# and -- revision 2 only -- lock. Rows keep wire order, so the offsets are the
# same for both revisions.
ROW_RAW = 1
ROW_BASE = 4
ROW_DELTA = 7
ROW_ACT = 10
ROW_LOCK = 11


def deltas(samples, pad):
    return [row[ROW_DELTA + pad] for row in samples]


def describe(samples, pad):
    series = deltas(samples, pad)
    if not series:
        return None
    ordered = sorted(series)
    return {
        "n": len(series),
        "mean": statistics.fmean(series),
        "sigma": statistics.pstdev(series) if len(series) > 1 else 0.0,
        "p10": ordered[max(0, int(len(ordered) * 0.10) - 1)],
        "p50": statistics.median(ordered),
        "p95": ordered[min(len(ordered) - 1, int(len(ordered) * 0.95))],
        "max": max(ordered),
        "min": min(ordered),
    }


def print_table(title, rows):
    print(title)
    print("  %-6s %6s %8s %8s %8s %8s %8s" %
          ("pad", "n", "mean", "sigma", "p50", "p95", "max"))
    for name, stat in rows:
        if stat is None:
            print("  %-6s (无数据)" % name)
            continue
        print("  %-6s %6d %8.1f %8.1f %8d %8d %8d" %
              (name, stat["n"], stat["mean"], stat["sigma"],
               stat["p50"], stat["p95"], stat["max"]))


def print_ramp(samples, seconds):
    """One row per second, so a pressure sweep reads as a curve.

    The board's response is not monotonic in press force: a light touch raises
    the reading (charge sharing) while a firm one lowers it (the finger loads
    the pad during the fixed charge window). The zero crossing is exactly the
    band where a press stops working, so it has to be seen, not assumed.
    """
    n = len(samples)
    buckets = max(1, int(round(seconds)))
    per = max(1, n // buckets)
    print("  时间(s)    头(绿)    胸(红)    裙(蓝)")
    for b in range(buckets):
        chunk = samples[b * per:(b + 1) * per]
        if not chunk:
            break
        med = [statistics.median([row[ROW_DELTA + p] for row in chunk])
               for p in range(3)]
        print("  %5.1f    %8.0f  %8.0f  %8.0f" % (b + 0.5, med[2], med[1], med[0]))

    print("")
    for pad, name in ((2, "头"), (1, "胸"), (0, "裙")):
        series = [row[ROW_DELTA + pad] for row in samples]
        first_cross = None
        for i in range(1, len(series)):
            if (series[i - 1] > 0) != (series[i] > 0):
                first_cross = i
                break
        extra = ""
        if first_cross is not None:
            extra = "，约 %0.1f 秒过零" % (first_cross / max(1.0, n / seconds))
        print("  %s：最大 %+d，最小 %+d，跨度 %d%s"
              % (name, max(series), min(series), max(series) - min(series), extra))


def recommend(static_stats, press_stats, pad):
    st = static_stats[pad]
    pr = press_stats[pad]
    if st is None or pr is None:
        return
    # One bumped sample during the untouched phase must not become the noise
    # floor: use the 10/90 percentiles, and only fall back to the true extremes
    # when they are not far apart.
    sigma = max(st["sigma"], 0.5)
    robust = max(abs(st["p10"]), abs(st["p95"]))
    extreme = max(abs(st["min"]), abs(st["max"]))
    noise_bound = extreme
    if extreme > 3.0 * max(robust, 1):
        noise_bound = max(robust, int(round(3.0 * sigma)))
        print("  （静止阶段出现过 %d 的离群读数，多半是碰到了板子；按 p95 拟合）" % extreme)
    # The pressed response may be negative (head pad on this board). Report and
    # fit magnitudes, and take the *weak* end of the distribution from the side
    # that faces zero, not from the strong side.
    negative = pr["p50"] < 0
    pr_level = abs(pr["p50"])
    press_low = abs(pr["p95"]) if negative else pr["p10"]
    snr = pr_level / (3.0 * sigma)

    lo = int(round(noise_bound * 1.5 + 1.0))
    hi = int(press_low * 0.8)
    suggest = max(lo, min(int(round(pr_level * 0.4)), hi)) if hi > lo else lo

    print("")
    print("%s 的拟合结果：" % PAD_NAMES[pad])
    print("  静止噪声  |delta| 上界 %d（极值 %d），sigma = %.1f"
          % (noise_bound, extreme, sigma))
    if negative:
        print("  按下      **负向**：中位 %d，弱端 %d，最负 %d"
              % (pr["p50"], press_low, pr["min"]))
        print("            这一路要按 |delta| 判定（TOUCH_POLARITY_EITHER），"
              "正负两种按法都能触发。")
    else:
        print("  按下      中位 %d，弱端 %d，最大 %d"
              % (pr["p50"], press_low, pr["max"]))
    print("  信噪比    中位 / (3 sigma) = %.1f" % snr)
    if snr < 2.0:
        print("  ⚠️  信噪比太低：阈值放宽也换不来稳定的触发，需要加长窗口/充电时间或改硬件。")
    elif hi <= lo:
        print("  ⚠️  静止噪声顶到了按下电平：这一路在这个配置下无法区分轻按和噪声。")
    else:
        print("  建议阈值  %d（须 > 静止上界 %d，且 < 按下 10%% 分位 %d）"
              % (suggest, noise_bound, press_low))
        if press_low / max(suggest, 1) < 1.3:
            print("  余量      仅 %.2f 倍，按压仍会偏难，建议继续加信号而不是压阈值。"
                  % (press_low / max(suggest, 1)))
        else:
            print("  余量      %.2f 倍，正常按压应当稳定触发。"
                  % (press_low / max(suggest, 1)))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", help="tty path; default auto-detected from VID:PID")
    ap.add_argument("--pad", default="head", choices=PAD_NAMES,
                    help="pad to press in phase 2 (default head)")
    ap.add_argument("--still", type=float, default=5.0,
                    help="seconds of untouched capture (default 5)")
    ap.add_argument("--press", type=float, default=6.0,
                    help="seconds of held capture (default 6)")
    ap.add_argument("--settle", type=float, default=1.5,
                    help="seconds between the prompt and the held capture (default 1.5)")
    ap.add_argument("--csv", help="write every received sample to this file")
    ap.add_argument("--ramp", action="store_true",
                    help="second phase is a pressure sweep (light -> firm) instead "
                         "of a fixed hold; prints one row per second")
    ap.add_argument("--ramp-seconds", type=float, default=15.0,
                    help="length of the pressure sweep (default 15)")
    ap.add_argument("--no-prompt", action="store_true",
                    help="skip the hold prompt; capture both phases back to back")
    args = ap.parse_args()

    if args.device:
        device, serial = args.device, "(given)"
    else:
        device, serial = find_probe_device()
    print("device %s (serial %s)" % (device, serial))

    fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    csv_fh = open(args.csv, "w") if args.csv else None
    try:
        configure(fd)
        reader = Reader(fd)

        # A stale buffer from a previous run is worse than no data.
        time.sleep(0.2)
        termios.tcflush(fd, termios.TCIFLUSH)

        # Wait for the config header: without it the numbers have no build.
        deadline = time.time() + 6.0
        while reader.header is None and time.time() < deadline:
            for kind, line in reader.lines(timeout=0.3):
                if kind == "header" and csv_fh:
                    csv_fh.write(line + "\n")
        if reader.header is None:
            raise SystemExit(
                "6 秒内没有收到遥测头。确认刷的是 cirno_touch_telemetry.bin，"
                "并且串口属于 1a86:8019（不是 Horco）。")
        print("cfg  %s" % reader.header)

        print("")
        print("阶段 1/2：所有焊盘都不要碰（%g 秒）" % args.still)
        still = collect(reader, args.still, _csv_hook(csv_fh))
        if not still:
            raise SystemExit("没有收到任何样本；串口打开了吗？")

        press_pad = PAD_NAMES.index(args.pad)
        if args.ramp:
            if not args.no_prompt:
                print("")
                print("阶段 2/2（压力扫描）：先轻轻按住【%s】（%s），然后在 %.0f 秒内"
                      "慢慢加力，最后一两秒保持最重，中途不要松手"
                      % (PAD_NAMES[press_pad], PAD_HUES[press_pad], args.ramp_seconds))
                sys.stdout.flush()
                time.sleep(args.settle)
            press = collect(reader, args.ramp_seconds, _csv_hook(csv_fh))
            if not press:
                raise SystemExit("扫描阶段没有收到样本；串口断了吗？")
            print("")
            print_table("阶段 1  静止 %.1f 秒" % args.still,
                        [(PAD_NAMES[i], describe(still, i)) for i in range(3)])
            print("")
            print("阶段 2  按 %s 由轻到重（%.0f 秒）" % (args.pad, args.ramp_seconds))
            print_ramp(press, args.ramp_seconds)
            print("  若曲线由正转负：轻按有感、重按反而消失，阈值必须落在正峰一侧，")
            print("  或者把判定改成 |delta|（两种按法都能触发）。")
            if args.csv:
                print("原始样本已写入 %s" % args.csv)
            return 0

        if not args.no_prompt:
            print("")
            print("阶段 2/2：现在把手指按在【%s】（%s）上，保持 %g 秒，"
                  "中途不要松手也不要换位置" % (PAD_NAMES[press_pad],
                                              PAD_HUES[press_pad], args.press))
            sys.stdout.flush()
            time.sleep(args.settle)
        press = collect(reader, args.press, _csv_hook(csv_fh))
        if not press:
            raise SystemExit("按下阶段没有收到样本；串口断了吗？")

        print("")
        rate = len(press) / args.press
        print_table("阶段 1  静止 %.1f 秒（%.0f 样本/秒）" % (args.still, len(still) / args.still),
                    [(PAD_NAMES[i], describe(still, i)) for i in range(3)])
        print("")
        print_table("阶段 2  按住 %s %.1f 秒" % (args.pad, args.press),
                    [(PAD_NAMES[i], describe(press, i)) for i in range(3)])

        # Crosstalk is what the arbitration rule sees: if another pad rises with
        # the pressed one, the dominance check can suppress the real press.
        target = describe(press, press_pad)
        for i in range(3):
            if i == press_pad:
                continue
            other = describe(press, i)
            if (other is not None and target is not None
                    and abs(target["p50"]) > 0):
                ratio = abs(other["p50"]) / abs(target["p50"])
                if ratio > 0.5:
                    print("  ⚠️  按 %s 时 %s 也抬到 %.0f%%，仲裁（需领先 1.5 倍）可能压住这一路。"
                          % (args.pad, PAD_NAMES[i], ratio * 100.0))

        static_stats = [describe(still, i) for i in range(3)]
        press_stats = [describe(press, i) for i in range(3)]
        recommend(static_stats, press_stats, press_pad)

        # Lock is not a measurement, but it changes what the numbers mean: a
        # capture taken while the pads are locked still measures the pads (they
        # keep sampling) but nothing on the strip reacted, so reporting it
        # alongside the numbers saves a session from being misread.
        locks = [lock_state(row) for row in still + press]
        if all(v is None for v in locks):
            print("lock      固件是 v1 报文（没有 lock 列）")
        else:
            locked = sum(1 for v in locks if v)
            print("lock      锁定样本 %d/%d%s"
                  % (locked, len(locks),
                     "（期间焊盘动作被静音，但不影响 delta）" if locked else ""))

        # The raw baseline can drift while a thermal transient settles; a slow
        # ramp here would look like "the head got weaker over the session".
        for i in range(3):
            b0 = still[0][ROW_BASE + i]
            b1 = still[-1][ROW_BASE + i]
            print("baseline %-5s %d -> %d (%+d)" % (PAD_NAMES[i], b0, b1, b1 - b0))

        print("")
        print("采样率 %.0f Hz，丢弃/畸形行 %d 条" % (rate, reader.dropped))
        if args.csv:
            print("原始样本已写入 %s" % args.csv)
        return 0
    finally:
        if csv_fh:
            csv_fh.close()
        os.close(fd)


def _csv_hook(csv_fh):
    if csv_fh is None:
        return None

    def write(values):
        csv_fh.write("D," + ",".join(str(v) for v in values) + "\n")

    return write


if __name__ == "__main__":
    sys.exit(main())
