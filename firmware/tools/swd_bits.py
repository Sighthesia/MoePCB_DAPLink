#!/usr/bin/env python3
"""把示波器导出的 SWD 波形 CSV 转成位序列，并解出请求帧 / 周转 / ACK / 数据。

用法：
    swd_bits.py <C1.csv> <C2.csv> [-o 输出名] [--th 1.65]

## 为什么必须先「重建包络桶」

`siglent-sds` 的 `get_waveform_tcp` 用 **min/max 包络**导出：每个桶写两行
（桶内 min 与桶内 max），**同一桶的两行时间戳只差几纳秒，桶间跳一个桶宽**。
2026-10-02 实测的时间差分布是 `{1ns: 3039, 499ns: 2919, 2ns: 909, 498ns: 846, ...}`。

**直接在原始行上做边沿检测，一次真实跳变会被数成两次。**
所以第一步必须按时间间隙把行分组成桶，每桶取 (min, max)：

    高电平判定 = 桶内 max > 门限      （桶里出现过高就算高）
    边沿时刻   = 桶中点               （桶宽内无法再细分）

桶宽只要远小于一个位周期就够用。100 µs/div 导出时桶宽约 50 ns，
而 105 kHz 的位周期是 9.5 µs —— 每位约 190 个桶。

## 输出

屏幕上打印，同时写 `<输出名>.txt`：突发清单、每个突发的完整位串、解出的帧。
文件名由 `-o` 给，两台探针用同一套命令就能直接对拍。
"""
import argparse
import csv
import statistics
import sys


def load_raw(path):
    t, v = [], []
    with open(path) as f:
        r = csv.reader(f)
        next(r)
        for a, b in r:
            t.append(float(a) * 1e6)      # 微秒
            v.append(float(b))
    return t, v


def to_buckets(t, v):
    """把 min/max 包络的行序列重组成均匀桶，返回 (桶中点时间, 桶min, 桶max)。"""
    n = len(t)
    if n < 3:
        return [], [], []
    gaps = [t[i + 1] - t[i] for i in range(n - 1)]
    med = statistics.median(gaps)
    thr = 0.3 * med if med > 0 else 0.0

    bt, bmin, bmax = [], [], []
    cur_t, cur_lo, cur_hi = t[0], v[0], v[0]
    for i in range(n - 1):
        if t[i + 1] - t[i] <= thr:          # 同一个桶
            cur_lo = min(cur_lo, v[i + 1])
            cur_hi = max(cur_hi, v[i + 1])
        else:                                  # 进入下一个桶
            bt.append(cur_t)
            bmin.append(cur_lo)
            bmax.append(cur_hi)
            cur_t, cur_lo, cur_hi = t[i + 1], v[i + 1], v[i + 1]
    bt.append(cur_t)
    bmin.append(cur_lo)
    bmax.append(cur_hi)
    return bt, bmin, bmax


def as_bits(bmax, th):
    """桶 -> 数字电平：桶内出现过高就算高（一个桶最多贡献一次跳变）。"""
    return [1 if x > th else 0 for x in bmax]


def segments(bits, bt):
    out, cur, st = [], bits[0], bt[0]
    for i in range(1, len(bits)):
        if bits[i] != cur:
            out.append((cur, st, bt[i]))
            cur, st = bits[i], bt[i]
    out.append((cur, st, bt[-1]))
    return out


def rising(bits, bt):
    return [bt[i] for i in range(1, len(bits)) if bits[i - 1] == 0 and bits[i] == 1]


def nominal_period(rise):
    """从**上升沿间隔的众数**估标称时钟周期。

    不要用段宽的众数：50% 方波的高、低两半宽度不完全相等，众数落在**半周期**上
    （实测 3.03 us 而真实周期是 6.14 us），后面按它切分会把每个时钟都切开。

    上升沿间隔没有这个问题：突发内全部等于标称周期，突发之间才是很大的空闲。
    """
    if len(rise) < 4:
        return 0.0
    d = [rise[i + 1] - rise[i] for i in range(len(rise) - 1)]
    bins = {}
    for x in d:
        k = round(x, 3)
        bins[k] = bins.get(k, 0) + 1
    return max(bins.items(), key=lambda kv: kv[1])[0]


def split_bursts(rise, period):
    """按「超过 1.5 个周期」切分突发。"""
    if not rise:
        return []
    thr = period * 1.5 if period > 0 else 30.0
    bursts, cur = [], [rise[0]]
    for i in range(1, len(rise)):
        if rise[i] - rise[i - 1] > thr:
            bursts.append(cur)
            cur = [rise[i]]
        else:
            cur.append(rise[i])
    bursts.append(cur)
    return bursts


def clock_score(bits, bt):
    """返回 (上升沿数, 估算周期)。"""
    r = rising(bits, bt)
    return len(r), nominal_period(r)


def level_at(bits, bt, tq):
    """取 tq 所在桶的电平（桶就是单位，取最近的桶）。"""
    import bisect
    i = bisect.bisect_left(bt, tq)
    best, bd = 0, 1e18
    for c in (i - 1, i, i + 1):
        if 0 <= c < len(bt):
            dd = abs(bt[c] - tq)
            if dd < bd:
                best, bd = c, dd
    return bits[best] if bd < 1e17 else 0


def DP_OFF(a2, a3):
    """DP 寄存器偏移：请求里的 A2/A3 就是偏移的 bit2/bit3（低两位恒为 0）。
    (A2,A3) = (0,0)->0x00 DPIDR  (1,0)->0x04 CTRL/STAT
              (0,1)->0x08 SELECT   (1,1)->0x0C RDBUFF
    于是读请求字节 = 偏移 | RnW(0x02)：DPIDR 读=0x02、RDBUFF 读=0x0E。"""
    return (a3 << 3) | (a2 << 2)


def decode(bits8):
    """校验一个 8 位窗口是否像 SWD 请求帧。

    位序（ADIv5）：start=1, APnDP, RnW, A2, A3, parity, stop=0, park=1

    **校验位只算 APnDP/RnW/A2/A3 这四位，不含 start。**
    两台探针都按这个规则（已与能工作的 XRDAP 线上帧逐位核对）：
      10111101  APnDP=0 RnW=1 A2=1 A3=1 -> 三位 1 -> parity=1  ✓
      11100001  APnDP=1 RnW=1 A2=0 A3=0 -> 两位 1 -> parity=0  ✓
      10100101  APnDP=0 RnW=1 A2=0 A3=0 -> 一位 1 -> parity=1  ✓
    写成 sum(f[:6]) % 2 会把 start 也算进去，于是全部误判为非法，
    正确帧反而被跳过。
    """
    f = [int(c) for c in bits8]
    ok = (f[0] == 1 and f[6] == 0 and f[7] == 1
          and sum(f[1:5]) % 2 == f[5])
    return f, ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv1")
    ap.add_argument("csv2")
    ap.add_argument("-o", "--out", default=None, help="输出文件名（不含 .txt）")
    ap.add_argument("--th", type=float, default=1.65)
    args = ap.parse_args()

    lines = []

    def say(s=""):
        print(s)
        lines.append(s)

    ch = {}
    for path in (args.csv1, args.csv2):
        name = path.rsplit("/", 1)[-1].replace(".csv", "")
        t, v = load_raw(path)
        bt, blo, bhi = to_buckets(t, v)
        bits = as_bits(bhi, args.th)
        ch[name] = (bt, blo, bhi, bits)
        say("  %-14s 原始 %d 行 -> %d 个包络桶  桶宽 %.1f ns  解码 %.3f..%.3f V"
            % (name, len(t), len(bt), (bt[1] - bt[0]) * 1000 if len(bt) > 1 else 0,
               min(v), max(v)))
        say("               桶内摆幅中位 %.3f V" % statistics.median(
            [h - l for h, l in zip(bhi, blo)]))

    names = list(ch)
    sc = {n: clock_score(ch[n][3], ch[n][0]) for n in names}
    for n in names:
        say("  %-14s 短段 %3d  估算周期 %s" % (
            n, sc[n][0], ("%.2f us = %.2f kHz" % (sc[n][1], 1e3 / sc[n][1])) if sc[n][1] else "-"))
    CLK = max(sc, key=lambda n: sc[n][0])
    if sc[CLK][0] == 0:
        say("  两路都没有方波特征 —— 本帧静止或为空帧，不猜。")
        _out(args.out, lines)
        return
    DAT = [n for n in names if n != CLK][0]
    say("  -> 时钟路 = %s   数据路 = %s" % (CLK, DAT))
    say()

    btC = ch[CLK][0]
    btD = ch[DAT][0]
    bitsC = ch[CLK][3]
    bitsD = ch[DAT][3]

    rise = rising(bitsC, btC)
    if not rise:
        say("  无时钟上升沿。")
        _out(args.out, lines)
        return
    bursts = split_bursts(rise, sc[CLK][1])

    say("  时钟突发 %d 段：" % len(bursts))
    for k, b in enumerate(bursts):
        per = statistics.median([b[i + 1] - b[i] for i in range(len(b) - 1)]) if len(b) > 2 else 0
        say("  #%-2d %4d 沿  %9.1f..%9.1f us  %s"
            % (k, len(b), b[0], b[-1],
               ("%.2f us/期 = %.2f kHz" % (per, 1e3 / per)) if per else "-"))

    say()
    say("  === 逐次传输解码 ===")
    for k, b in enumerate(bursts):
        if not (12 <= len(b) <= 64):
            continue
        s = "".join(str(level_at(bitsD, btD, e)) for e in b)
        say()
        say("  突发#%d  %d 个时钟" % (k, len(b)))
        for i in range(0, len(s), 40):
            say("    %3d| %s" % (i, s[i:i + 40]))
        # 只在沿#0 起步解一次。原先在整个串上滑窗扫，而 decode() 的判据
        # 在全是 1 的数据段里会误命中，一次传送被重复报成 4 次「合法帧」。
        # 46 个时钟 = 8 请求 + 1 周转 + 3 ACK + 34 退避，装不下多个传送。
        # 仍然滑窗扫，但**命中就 break**：一路传输的请求帧只可能在开头。
        for i in range(len(s) - 7):
            f, ok = decode(s[i:i + 8])
            if not ok:
                continue
            say("    ** 合法请求帧 @沿#%-3d %s  start=1 APnDP=%d(%s) RnW=%d(%s) "
                "A2=%d A3=%d parity=%d stop=0 park=1  [偏移 0x%X]"
                % (i, s[i:i + 8], f[1], "AP" if f[1] else "DP", f[2],
                   "读" if f[2] else "写", f[3], f[4], f[5], DP_OFF(f[3], f[4])))
            rest = s[i + 8:]
            if len(rest) >= 4:
                ackv = int(rest[1]) | int(rest[2]) << 1 | int(rest[3]) << 2
                say("       周转=%s  ACK=%s%s -> 0b%s"
                    % (rest[0], rest[1:4],
                       "  (ACK_OK)" if ackv == 1 else "", format(ackv, "03b")))
            if len(rest) >= 4 + 32:
                best = None
                for sh in (0, 1, 2, -1):
                    if len(rest) < 4 + 32 + abs(sh):
                        continue
                    db = rest[4 + sh:36 + sh]
                    par = rest[36 + sh] if len(rest) > 36 + sh else "?"
                    pop = sum(int(x) for x in db)
                    ok = (par == str(pop % 2))
                    if best is None or (ok and not best[0]):
                        val = sum(int(x) << j for j, x in enumerate(db))
                        best = (ok, sh, val, par, pop)
                ok, sh, val, par, pop = best
                say("       数据 32 位 LSB 在先 = 0x%08X   奇偶位=%s (popcount=%d %s)  "
                    "[相位平移 %+d 位后自洽]" % (val, par, pop,
                                          "一致" if ok else "不一致", sh))
            break        # 一路传输只有一个请求帧，命中即停（见上面的注释）
    _out(args.out, lines)


def _out(name, lines):
    if not name:
        return
    with open(name + ".txt", "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n  已保存 -> %s.txt" % name)


if __name__ == "__main__":
    main()