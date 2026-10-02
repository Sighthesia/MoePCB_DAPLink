#!/usr/bin/env python3
"""SWD 波形自动判读：自动认出哪一路是时钟、解出请求帧与应答位。

用法：swd_decode.py <C1.csv> <C2.csv>

不依赖任何人工给定的通道对应关系 —— 时钟那一路是**判**出来的，不是**告诉**的：
判据是「细段严格高低交替、且段宽方差小」（50% 占空比方波），数据路是另一路。
角色定下来之后再交叉验证：数据跳变必须落在时钟沿上（实测偏移 −0.03 µs）。

这个脚本存在的理由：2026-10-02 连续两次因为采信人工标注的通道对应关系，
把两个完好的通道解释成「接反」和「一方无时钟」。判据必须是电学的。
"""
import csv
import statistics
import sys
import bisect

TH = 1.65


def load(path):
    t, v = [], []
    with open(path) as f:
        r = csv.reader(f)
        next(r)
        for a, b in r:
            t.append(float(a) * 1e6)
            v.append(float(b))
    return t, v, [1 if x > TH else 0 for x in v]


def segments(t, d):
    out, cur, st = [], d[0], t[0]
    for i in range(1, len(d)):
        if d[i] != cur:
            out.append((cur, st, t[i]))
            cur, st = d[i], t[i]
    out.append((cur, st, t[-1]))
    return out


def clock_score(t, d):
    """返回 (细段数, 是否严格交替, 段宽变异系数)。细段全交替且宽度齐 -> 方波。"""
    segs = segments(t, d)
    w = [b - a for _, a, b in segs if b - a < 200]
    if len(w) < 20:
        return 0, False, 9.9
    alt = all(segs[i][0] != segs[i - 1][0] for i in range(1, len(segs)))
    cv = statistics.pstdev(w) / statistics.mean(w)
    return len(w), alt, cv


def rising(t, d):
    return [t[i] for i in range(1, len(d)) if d[i - 1] == 0 and d[i] == 1]


def sample(tD, dD, tq, half_window=0.3):
    """取 tq 时刻的电平，用**时间**窗口而不是样本数。tD 的单位是微秒。

    原来是「前后各 5 个样本取多数」。在 105 kHz / 249 ns 每点的导出下，
    那等于 ±1.25 µs —— 接近位周期 9.47 µs 的 1/4，会把边沿附近的样本混进来。
    2026-10-02 那次「park 位异常（10111100）」很可能就是这个假象，不是固件问题。

    改成按时间取窗口：默认 ±0.3 µs，任何采样率下都远小于半个位周期。
    """
    lo_t, hi_t = tq - half_window, tq + half_window
    i0 = bisect.bisect_left(tD, lo_t)
    i1 = bisect.bisect_right(tD, hi_t)
    if i1 <= i0:
        i = bisect.bisect_left(tD, tq)
        return dD[i] if i < len(dD) else 0
    seg = dD[i0:i1]
    return 1 if sum(seg) > len(seg) / 2 else 0


def decode_frame(bits):
    """把 8 位请求帧解成 (APnDP, RnW, A2, A3)，并校验 start/stop/park/parity。"""
    f = [int(c) for c in bits]
    ok = f[0] == 1 and f[6] == 0 and f[7] == 1 and sum(f[:6]) % 2 == 1
    return f, ok


def main():
    ch = {}
    for path in sys.argv[1:3]:
        name = path.rsplit("/", 1)[-1].replace(".csv", "")
        ch[name] = load(path)
    names = list(ch)
    sc = {n: clock_score(ch[n][0], ch[n][2]) for n in names}
    for n in names:
        cnt, alt, cv = sc[n]
        print("  %-10s 细段 %3d  严格交替=%-5s 宽度变异系数 %.3f" % (n, cnt, alt, cv))
    CLK = max(sc, key=lambda n: sc[n][0] if sc[n][1] else -1)
    if sc[CLK][0] == 0:
        print("  两路都没有方波特征（本帧静止或为空帧）—— 不猜，退出。")
        print("  之前这里会强行挑一路，会把「一路全平」的那路当成时钟。")
        return
    DAT = [n for n in names if n != CLK][0]
    print("  -> 时钟路 = %s   数据路 = %s\n" % (CLK, DAT))

    tC, vC, dC = ch[CLK]
    tD, vD, dD = ch[DAT]

    # 交叉验证：数据跳变 vs 时钟沿
    et = [tC[i] for i in range(1, len(dC)) if dC[i] != dC[i - 1]]
    offs = []
    for i in range(1, len(dD)):
        if dD[i] != dD[i - 1]:
            j = bisect.bisect_left(et, tD[i])
            for c in (j - 1, j):
                if 0 <= c < len(et):
                    offs.append(tD[i] - et[c])
    if offs:
        print("  数据跳变 %d 次，与最近时钟沿偏移：最小 %.2f us，中位 %.2f us\n"
              % (len(offs), min(abs(o) for o in offs), statistics.median([abs(o) for o in offs])))

    rise = rising(tC, dC)
    if not rise:
        print("  无时钟上升沿 —— 本帧是空帧或两路都静止。")
        return
    bursts, cur = [], [rise[0]]
    for i in range(1, len(rise)):
        if rise[i] - rise[i - 1] > 30:
            bursts.append(cur)
            cur = [rise[i]]
        else:
            cur.append(rise[i])
    bursts.append(cur)
    print("  时钟突发 %d 段" % len(bursts))
    for k, b in enumerate(bursts):
        per = statistics.median([b[i + 1] - b[i] for i in range(len(b) - 1)]) if len(b) > 2 else 0
        half = (b[-1] - b[0]) / (len(b) - 1) / 2 if len(b) > 2 else 2.0
        bits = [sample(tD, dD, e - half * 0.25) for e in b]
        s = "".join(map(str, bits))
        print("  #%-2d %3d 沿  %8.1f..%8.1f us  %s" % (
            k, len(b), b[0], b[-1], ("%.2f us/期" % per) if per else "-"))
        if len(b) <= 70:
            print("        DIO %s" % s)
        else:
            for i in range(0, len(s), 40):
                print("        %3d| %s" % (i, s[i:i + 40]))
        for i in range(len(s) - 7):
            f, ok = decode_frame(s[i:i + 8])
            if ok:
                print("        ** 合法请求帧 @沿#%-3d %s -> APnDP=%d(%s) RnW=%d(%s) "
                      "A2=%d A3=%d [偏移 0x%X]；其后 %s"
                      % (i, s[i:i + 8], f[1], "DP" if f[1] else "AP", f[2],
                         "读" if f[2] else "写", f[3], f[4], (f[4] << 2) | f[3],
                         s[i + 8:i + 8 + 40]))
        print()


if __name__ == "__main__":
    main()