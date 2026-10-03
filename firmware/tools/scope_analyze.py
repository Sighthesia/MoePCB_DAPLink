#!/usr/bin/env python3
"""分析示波器导出的 SWD 波形 CSV，回答三个问题：

1. **哪个通道是时钟** —— 按跳变密度判定，不采信通道标注
   （AGENTS.md 教训 16：标注是人的动作，验证是读数的动作）
2. **SWDIO 到底有没有被驱动** —— 电平分布 + 平台中位数
3. **SWCLK 的过冲/下冲有多严重** —— 超出 0 V 和 3.3 V 轨的样本占比

用法:
    python3 firmware/tools/scope_analyze.py c1.csv c2.csv
    python3 firmware/tools/scope_analyze.py c1.csv --expect dio

CSV 格式: 第一行表头 `time_s,voltage_v`，第一列是**秒**。
"""
import argparse
import csv
import statistics


def load(path):
    t, v = [], []
    with open(path) as f:
        rd = csv.reader(f)
        head = next(rd, None)
        if head and head[0] not in ("time_s", "time"):
            f.seek(0)
            rd = csv.reader(f)
            next(rd, None)
        for row in rd:
            if len(row) < 2:
                continue
            try:
                t.append(float(row[0]))
                v.append(float(row[1]))
            except ValueError:
                continue
    return t, v


def thr_of(v):
    """阈值取高低平台之间的中点，不写死 1.65 —— 量程变了会自动跟。"""
    s = sorted(v)
    lo, hi = s[len(s) // 20], s[-len(s) // 20]
    return (lo + hi) / 2.0, lo, hi


def stats(path):
    t, v = load(path)
    if not v:
        print(f"{path}: 没有数据点 —— **先怀疑空帧，别当成没有波形**")
        print("        （AGENTS.md 教训 14：max_points 给小了会返回 0 点）")
        return None
    thr, lo_p, hi_p = thr_of(v)
    # 记录阈值穿越的时刻，用来算间隔的**规律性**
    cross = [t[i] for i in range(1, len(v)) if (v[i - 1] < thr) != (v[i] < thr)]
    gaps = [(cross[i + 1] - cross[i]) for i in range(len(cross) - 1)]
    # 判方波 vs 噪声：间隔的中位数与离散度。噪声的间隔五花八门，
    # 真方波的间隔高度一致。**只看穿越次数会被噪声骗**（噪声在阈值中间
    # 能产生上万次假穿越，比真时钟还多）。
    jitter = None
    if len(gaps) >= 8:
        med = statistics.median(gaps)
        if med > 0:
            iqr = statistics.quantiles(gaps, n=4)
            jitter = (iqr[2] - iqr[0]) / med      # 越小越像周期性方波
    hi = [x for x in v if x > thr]
    lo = [x for x in v if x <= thr]
    return {
        "n": len(v),
        "span_ms": (t[-1] - t[0]) * 1e3 if len(t) > 1 else 0.0,
        "min": min(v), "max": max(v), "thr": thr,
        "edges": len(cross),
        "jitter": jitter,
        "gap_med_ms": statistics.median(gaps) * 1e3 if gaps else None,
        "low_pct": len(lo) / len(v) * 100,
        "lo_med": statistics.median(lo) if lo else None,
        "hi_med": statistics.median(hi) if hi else None,
        "under_pct": sum(1 for x in v if x < 0) / len(v) * 100,
        "over_pct": sum(1 for x in v if x > 3.5) / len(v) * 100,
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv", nargs="+", help="一个或两个通道的 CSV")
    ap.add_argument("--rail", type=float, default=3.3, help="标称轨电压")
    args = ap.parse_args()

    res = [(p, stats(p)) for p in args.csv]
    for p, s in res:
        if not s:
            continue
        print(f"\n=== {p} ===")
        print(f"  点数 {s['n']}  跨度 {s['span_ms']:.2f} ms")
        print(f"  电压 {s['min']:.3f} .. {s['max']:.3f} V   阈值 {s['thr']:.3f} V")
        print(f"  低电平占比 {s['low_pct']:.1f}%   阈值穿越 {s['edges']} 次")
        if s["gap_med_ms"] is not None and s["jitter"] is not None:
            print(f"  穿越间隔中位 {s['gap_med_ms']:.4f} ms"
                  f"   离散度(IQR/中位) {s['jitter']:.3f}"
                  f"   {'<- 高度规律，像时钟' if s['jitter'] < 0.15 else '<- 无规律，噪声'}")
        elif s["gap_med_ms"] is not None:
            print(f"  穿越间隔中位 {s['gap_med_ms']:.4f} ms"
                  f"   （只有 {s['edges']} 次穿越，不足以判规律性）")
        else:
            print(f"  穿越不足 2 次，算不出间隔")
        if s["hi_med"] is not None:
            print(f"  高平台中位 {s['hi_med']:.3f} V   低平台中位 "
                  f"{s['lo_med']:.3f} V" if s["lo_med"] is not None else "")
        print(f"  下冲(<0V) {s['under_pct']:.2f}%   过冲(>{args.rail + 0.2:.1f}V) "
              f"{s['over_pct']:.2f}%")

    if len(res) == 2 and all(s for _, s in res):
        a, b = res[0][1], res[1][1]
        print("\n=== 通道归属判定（按间隔规律性，不看标注）===")
        # 判据：间隔离散度小的才是时钟。**不能比穿越次数** ——
        # 噪声在阈值中间能产生上万次假穿越，比真时钟还多。
        ja = a["jitter"] if a["jitter"] is not None else 9e9
        jb = b["jitter"] if b["jitter"] is not None else 9e9
        clk, dio = (0, 1) if ja <= jb else (1, 0)
        names = [res[0][0], res[1][0]]
        print(f"  时钟: {names[clk]}   (离散度 {res[clk][1]['jitter']}"
              f", 间隔 {res[clk][1]['gap_med_ms']} ms)")
        print(f"  数据: {names[dio]}   (离散度 {res[dio][1]['jitter']},"
              f" 穿越 {res[dio][1]['edges']} 次)")
        d = res[dio][1]
        if d["low_pct"] < 1.0:
            print(f"  -> {names[dio]} 全程高（低电平 {d['low_pct']:.1f}%）。")
            print("     **注意：推挽驱高和高阻上拉的静态电平都是 3.3V，这个判据区分不了**")
            print("     （AGENTS.md 教训 13）。要分清必须用固件自证读 CFG nibble，")
            print("     见 swd_seq_probe.py。")


if __name__ == "__main__":
    main()