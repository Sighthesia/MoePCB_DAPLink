# AI 生成稿 → 四层纯色 PCB 图层分离
#
# 背景：PCB/marisa/pcb_art_converter_marisa.py 的阈值是为「实拍照」调的
# （木纹背景分割 + 板内光照归一化 + 暖色 FR4 判据）。AI 生成稿的配色约定
# 完全不同（纯黑背景、冷绿色 FR4、暖白丝印），直接套用会产出：
#   - 板轮廓占满 100%（木纹判据找不到背景）
#   - 丝印层 0 个连通块（暖白色相不在 80..135）
#   - 金发与星星被涂成绿色（冷绿 S 落在「暖色 FR4」区间）
# 因此 AI 稿走本脚本：Lab 空间最近邻色板映射，不需要背景分割与光照归一化。
#
# 用法: python3 ai_art_converter.py <输入图> [输出目录]
import sys
import os
import cv2
import numpy as np

# AI 稿的实际主色（对 final_gpt-image-2.6-sunburst.png 做 kmeans=6 实测得到）；
# 括号里是输出用的显示色（BGR），按实物工艺取：黑油墨 / 黄绿 FR4 / 暖金铜 / 白丝印
PALETTE = [
    ("ink",    "none",            (0, 0, 0),        (26, 26, 22)),     # 黑色阻焊油墨 → 不上层
    ("fr4",    "Top_SolderMask",  (94, 139, 106),   (92, 130, 96)),    # 黄绿 FR4 开窗
    ("copper", "Top_Copper",      (130, 187, 217),  (140, 178, 215)),  # 暖金裸铜 (BGR)
    ("silk",   "Top_Silkscreen",  (226, 238, 243),  (238, 240, 242)),  # 暖白丝印
]


def map_to_palette(img):
    """Lab 空间最近邻映射。Lab 比 BGR 更接近感知距离，四色间距足够大时不需调参。"""
    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB).astype(np.float32)
    plab = np.array([
        cv2.cvtColor(np.uint8([[[b, g, r]]]), cv2.COLOR_BGR2LAB)[0, 0]
        for _, _, (b, g, r), _ in PALETTE
    ], np.float32)
    dist = ((lab[:, :, None, :] - plab[None, None, :, :]) ** 2).sum(-1)
    idx = np.argmin(dist, axis=2)
    # 生成图不是真正的纯色（实测 4 色稿仍有约 880 级色阶），边界带抗锯齿过渡像素
    # 会被最近邻切成零碎小岛（未处理时铜层 3632 个连通块）。用邻域多数表决清掉。
    vote = 7
    n = len(PALETTE)
    stack = np.stack([(idx == i).astype(np.float32) for i in range(n)], -1)
    smooth = cv2.boxFilter(stack, -1, (vote, vote), normalize=True)
    idx = np.argmax(smooth, axis=2)
    out = np.zeros_like(img)
    for i, (_, _, _, disp) in enumerate(PALETTE):
        out[idx == i] = disp
    return out, idx


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "AI_Reference/final_gpt-image-2.6-sunburst.png"
    outdir = sys.argv[2] if len(sys.argv) > 2 else "AI_Reference/layers"
    os.makedirs(outdir, exist_ok=True)

    img = cv2.imread(src)
    if img is None:
        raise SystemExit(f"无法读取: {src}")
    out, idx = map_to_palette(img)

    # 分层导出（层名与 pcb_art_converter_marisa.py 保持一致，便于互换比对）
    names = [p[0] for p in PALETTE]
    ink_i = names.index("ink")
    fr4_i, cu_i, silk_i = names.index("fr4"), names.index("copper"), names.index("silk")

    board = ((idx != ink_i) * 255).astype(np.uint8)          # 黑背景=板外
    copper = ((idx == cu_i) * 255).astype(np.uint8)
    s_mask = (((idx == fr4_i) | (idx == cu_i)) * 255).astype(np.uint8)  # 开窗含铜
    silk = ((idx == silk_i) * 255).astype(np.uint8)

    cv2.imwrite(os.path.join(outdir, "01_Edge_Cuts.png"), board)
    cv2.imwrite(os.path.join(outdir, "02_Top_Copper.png"), copper)
    cv2.imwrite(os.path.join(outdir, "03_Top_SolderMask.png"), s_mask)
    cv2.imwrite(os.path.join(outdir, "04_Top_Silkscreen.png"), silk)
    cv2.imwrite(os.path.join(outdir, "00_Palette_Mapped.png"), out)

    total = idx.size
    for i, (nm, _, _, _) in enumerate(PALETTE):
        print(f"  {nm:7s} {100.0 * (idx == i).sum() / total:5.1f}%")
    print(f"[导出] {outdir}/01..04 与 00_Palette_Mapped.png")


if __name__ == "__main__":
    main()
