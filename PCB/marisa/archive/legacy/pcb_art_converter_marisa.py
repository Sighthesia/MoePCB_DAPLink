# Marisa ArtPCB 图层分离脚本
# 参考: ../reimu/pcb_art_converter_optimized.py (同仓库 reimu 分支的图层分离流程)
# 与 reimu 版的差异: 输入是实拍照片(木纹桌面背景、光照不均)而非纯色渲染图，
# 因此增加 1) 木纹背景分割 2) 板内光照归一化，再套用同一套图层阈值/DXF 导出。
import os
import cv2
import numpy as np
from scipy.ndimage import gaussian_filter1d

# ==================== 1. 基础配置 ====================
IMAGE_PATH = '90ad34f5-74b6-438b-98c2-a56ebfc21e9e.jpg'
OUTPUT_DXF = 'Marisa_ArtPCB_Layers.dxf'
OUTPUT_DIR = 'PCB_Layers_PNG'
TARGET_MAX_DIM_MM = 98.0

# ==================== 2. 均值漂移平坦化 + 背景分割 ====================
print("1. 加载图像并执行金字塔均值漂移平坦化...")
img = cv2.imread(IMAGE_PATH)
h, w = img.shape[:2]

# 先 2x 上采样再做平坦化：原图有效彩色分辨率只有约 165 DPI(JPEG 4:2:0 色度半采样)，
# 且实际色阶过渡带宽 6 px(约 0.46 mm)。硬阈值直接作用于原图会把这些过渡带
# 全部归入某一侧，产生台阶状锯齿。放大后平坦化让均值漂移在更细的尺度上收敛，
# 边界偏移量按上采样倍数缩小。
UPSCALE = 2
img_up = cv2.resize(img, None, fx=UPSCALE, fy=UPSCALE, interpolation=cv2.INTER_CUBIC)
img_flat = cv2.pyrMeanShiftFiltering(img_up, sp=8 * UPSCALE, sr=22, maxLevel=3)
hsv = cv2.cvtColor(img_flat, cv2.COLOR_BGR2HSV)
Hc, Sc, Vc = hsv[:, :, 0].astype(int), hsv[:, :, 1].astype(int), hsv[:, :, 2].astype(int)
h, w = img_flat.shape[:2]  # 以下全部在放大后坐标系中工作
k = lambda n: int(round(n * UPSCALE))  # 形态学核尺寸按上采样倍数缩放

# 木纹桌面: 橙色色调、高饱和。用"非木纹"最大连通域 + 孔洞填充得到板轮廓
print("2. 分割木纹背景，提取板轮廓...")
wood = ((Hc >= 4) & (Hc <= 20) & (Sc >= 55)).astype(np.uint8)
wood = cv2.morphologyEx(wood, cv2.MORPH_CLOSE, np.ones((k(15), k(15)), np.uint8))
wood = cv2.morphologyEx(wood, cv2.MORPH_OPEN, np.ones((k(9), k(9)), np.uint8))
n_lab, lab = cv2.connectedComponents(1 - wood, connectivity=4)
best_id, best_area = 0, 0
for i in range(1, n_lab):
    a = int((lab == i).sum())
    if a > best_area:
        best_area, best_id = a, i
board = ((lab == best_id) * 255).astype(np.uint8)
board = cv2.morphologyEx(board, cv2.MORPH_CLOSE, np.ones((k(9), k(9)), np.uint8))
board = cv2.morphologyEx(board, cv2.MORPH_OPEN, np.ones((k(5), k(5)), np.uint8))
cnts, _ = cv2.findContours(board, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
board_cnt = max(cnts, key=cv2.contourArea)
board = np.zeros((h, w), np.uint8)
cv2.drawContours(board, [board_cnt], -1, 255, -1)

# 板边 DRC 安全间距内缩(与 reimu 版一致)
k_edge = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k(7), k(7)))
board_inner = cv2.erode(board, k_edge)

# ==================== 3. 板内光照归一化 ====================
# 实拍照片板面亮度不均(阴影/高光)，先除以局部亮度场再分阈值
print("3. 板内光照归一化(消除阴影/高光造成的阈值漂移)...")
sel_f = (board > 0).astype(np.float32)
Vb = cv2.blur(Vc.astype(np.float32) * sel_f, (k(151), k(151))) / np.maximum(
    cv2.blur(sel_f, (k(151), k(151))), 1e-3)
Vnorm = np.clip(Vc / np.maximum(Vb, 1) * 180.0, 0, 255).astype(np.uint8)
Hn, Sn = Hc, Sc  # 色调/饱和度不归一化，只用 V

# ==================== 4. 色彩分层 ====================
print("4. 提取工艺图层...")
inb = board_inner > 0

# 逐像素硬阈值在 13 px/mm 的实拍照上会产出大量单像素碎片：实测油墨层有 254 个
# 小于 100 px 的孤立小块(中位 1x1 px)，全部是 JPEG 块噪声而不是图案。
# 改用「多数表决」：先算软得分，再用盒滤波取邻域多数，最后二值化。
# 这同时消灭碎片与锯齿，且不需要事后 morphology 修补。
VOTE = k(7) | 1  # 表决窗口(奇数)，等价于原图 7x7

def majority(score):
    """score: float/bool array -> 邻域多数表决后的 bool"""
    s = cv2.boxFilter(score.astype(np.float32), -1, (VOTE, VOTE), normalize=True)
    return s > 0.5

# 先算各层的软得分(0/1)，注意它们互为竞争关系，用逐个消减的顺序执行
score_ink = ((Vnorm < 118) & (Hn >= 70)).astype(np.float32)
score_silk = ((Hn >= 80) & (Hn <= 135) & (Vnorm >= 178) & (Sn < 75)).astype(np.float32)
score_fr4 = ((Hn >= 14) & (Hn <= 45) & (Sn >= 55) & (Vnorm >= 110)).astype(np.float32)
score_copper = (((Hn >= 6) & (Hn <= 42) & (Sn < 55) & (Vnorm >= 152)) |
                # 暖色中饱和且亮 → 铜(头发阴影/浅金细边)
                ((Hn >= 14) & (Hn <= 45) & (Sn >= 55) & (Sn < 82) & (Vnorm >= 160))).astype(np.float32)

mask_ink = majority(score_ink) & inb
mask_silk_white = majority(score_silk) & inb & ~mask_ink
for m in (mask_ink, mask_silk_white):
    score_fr4[m] = 0
    score_copper[m] = 0
mask_fr4 = majority(score_fr4) & inb & ~mask_ink & ~mask_silk_white
score_copper[mask_fr4] = 0
mask_copper_metal = majority(score_copper) & inb & ~mask_ink & ~mask_silk_white & ~mask_fr4
# 剩余像素兑底：亮中性归铜，暖高饱和归 FR4，亮冷色归丝印，其余留在油墨
rest = inb & ~mask_ink & ~mask_silk_white & ~mask_fr4 & ~mask_copper_metal
mask_copper_metal |= rest & (Sn < 55) & (Vnorm >= 152)
mask_fr4 |= rest & (Hn >= 14) & (Hn <= 45) & (Sn >= 55)
mask_silk_white |= rest & (Hn >= 80) & (Hn <= 135) & (Sn < 75) & (Vnorm >= 178)

# 挂件区域不做任何强制归类。2026-11-01 实测：八边形挂件本体是橄榄绿 FR4 扇区
# (HSV≈22,90,140) + 浅金细边 + 黑油墨格线，与周围 FR4 同色系。
# 早期版本假设它是整块金皮并强制归铜，导致整个挂件被错染成铜色、且矩形/凸包
# 掩膜的硬边直接印在输出上。正常阈值已能正确分离它的橄榄绿扇区与黑格线，
# 不需要任何局部干顶。
raw_copper = (mask_copper_metal & ~mask_fr4 & ~mask_silk_white & ~mask_ink).astype(np.uint8) * 255
raw_mask = (mask_fr4 | raw_copper).astype(np.uint8) * 255
raw_silk = (mask_silk_white & ~mask_ink).astype(np.uint8) * 255
raw_board = board
# 中值滤波只用来抹掉孤立噪点，半径必须小。原 reimu 版用 5 是针对纯色渲染图，
# 在 13 px/mm 的实拍照上半径 5 会把约 0.38 mm 的细描边整个吃掉。
# 上采样后内核按倍数缩放，等价于原图上的 3x3，只杀单像素噪声。
raw_copper = cv2.medianBlur(raw_copper, 3)
raw_mask = cv2.medianBlur(raw_mask, 3)
raw_silk = cv2.medianBlur(raw_silk, 3)

# 清除各层小噪点。阔值按面积算，但必须区分「孤立噪点」和「被切断的细描边」：
# 实测油墨层有 49 个 [15,60) px 的小块，它们是插画描边而非噪声，删掉会让黑线断成碎点。
# 改用更小的阔值 + 长宽比判定：细长小块（描边片段）保留，近圆孤立小块删除。
def drop_small(mask_u8, min_area, keep_slivers=True):
    n, l, stats, _ = cv2.connectedComponentsWithStats(mask_u8, connectivity=8)
    out = np.zeros_like(mask_u8)
    for i in range(1, n):
        area = stats[i, cv2.CC_STAT_AREA]
        ww, hh = stats[i, cv2.CC_STAT_WIDTH], stats[i, cv2.CC_STAT_HEIGHT]
        if area >= min_area:
            out[l == i] = 255
        elif keep_slivers and max(ww, hh) >= 3 * max(min(ww, hh), 1) and max(ww, hh) >= k(6):
            out[l == i] = 255  # 细长 = 描边片段，保留
    return out

raw_copper = drop_small(raw_copper, k(10) ** 2 // 4)
raw_silk = drop_small(raw_silk, k(10) ** 2 // 4)
# FR4 单独部分(不含铜)也要去斑：这些 JPEG 噪声小岛会在开窗层产出数百个碎多边形。
# 先合成铜层再 drop，保证含铜的开窗区块不会被误删。
raw_mask = (mask_fr4 | raw_copper).astype(np.uint8) * 255
fr4_only = cv2.bitwise_and(raw_mask, cv2.bitwise_not(raw_copper))
fr4_only = drop_small(fr4_only, k(10) ** 2 // 4)
raw_mask = cv2.bitwise_or(fr4_only, raw_copper)

# ==================== 5. 矢量化(与 reimu 版相同的缝合/平滑算法) ====================
def bridge_polygon_with_holes(exterior_pts, holes_pts_list):
    if len(holes_pts_list) == 0:
        return exterior_pts
    current_exterior = [tuple(p) for p in exterior_pts]
    sorted_holes = sorted(holes_pts_list, key=lambda h_: np.min(h_[:, 0]))
    for hole in sorted_holes:
        hole_pts = [tuple(p) for p in hole]
        min_idx = np.argmin([pt[0] for pt in hole_pts])
        h_pt = hole_pts[min_idx]
        dists = [np.hypot(p[0] - h_pt[0], p[1] - h_pt[1]) for p in current_exterior]
        ext_idx = np.argmin(dists)
        reordered_hole = hole_pts[min_idx:] + hole_pts[:min_idx]
        reordered_hole = reordered_hole[::-1]
        cut_point = current_exterior[ext_idx]
        current_exterior = (
            current_exterior[:ext_idx + 1] +
            reordered_hole +
            [reordered_hole[0], cut_point] +
            current_exterior[ext_idx + 1:]
        )
    return np.array(current_exterior)

def smooth_contour_gaussian(pts, sigma=1.8):
    if len(pts) < 6:
        return pts
    x_smooth = gaussian_filter1d(pts[:, 0].astype(np.float64), sigma=sigma, mode='wrap')
    y_smooth = gaussian_filter1d(pts[:, 1].astype(np.float64), sigma=sigma, mode='wrap')
    return np.column_stack((x_smooth, y_smooth))

def extract_clean_polygons(mask, min_area=25, sigma=1.8, epsilon=0.5):
    cnts, hier = cv2.findContours(mask, cv2.RETR_TREE, cv2.CHAIN_APPROX_NONE)
    if hier is None or len(cnts) == 0:
        return []
    hier = hier[0]
    final_polys = []
    for i, c in enumerate(cnts):
        if cv2.contourArea(c) < min_area:
            continue
        depth = 0
        p = hier[i][3]
        while p != -1:
            depth += 1
            p = hier[p][3]
        if depth % 2 == 0:
            c_smooth = smooth_contour_gaussian(c.reshape(-1, 2), sigma=sigma)
            c_approx = cv2.approxPolyDP(c_smooth.astype(np.float32), epsilon, closed=True).reshape(-1, 2)
            holes = []
            child_idx = hier[i][2]
            while child_idx != -1:
                child_cnt = cnts[child_idx]
                if cv2.contourArea(child_cnt) >= min_area:
                    h_smooth = smooth_contour_gaussian(child_cnt.reshape(-1, 2), sigma=sigma)
                    h_approx = cv2.approxPolyDP(h_smooth.astype(np.float32), epsilon, closed=True).reshape(-1, 2)
                    if len(h_approx) >= 3:
                        holes.append(h_approx)
                child_idx = hier[child_idx][0]
            bridged = bridge_polygon_with_holes(c_approx, holes)
            if len(bridged) >= 3:
                final_polys.append(bridged)
    return final_polys

print("5. 提取矢量多边形...")
# sigma/epsilon 都是像素量，必须随上采样缩放，否则在放大图上相当于过度模糊
poly_board = [cv2.approxPolyDP(
    smooth_contour_gaussian(board_cnt.reshape(-1, 2), sigma=2.5 * UPSCALE).astype(np.float32),
    0.6 * UPSCALE, closed=True).reshape(-1, 2)]
poly_copper = extract_clean_polygons(raw_copper, min_area=k(60) ** 2 // 4,
                                    sigma=1.2 * UPSCALE, epsilon=0.35 * UPSCALE)
poly_mask = extract_clean_polygons(raw_mask, min_area=k(60) ** 2 // 4,
                                  sigma=1.2 * UPSCALE, epsilon=0.35 * UPSCALE)
poly_silk = extract_clean_polygons(raw_silk, min_area=k(40) ** 2 // 4,
                                  sigma=0.8 * UPSCALE, epsilon=0.25 * UPSCALE)

# ==================== 6. DXF 与 PNG 导出 ====================
def export_dxf(layers_dict, out_file, target_h_mm=TARGET_MAX_DIM_MM):
    board_pts = layers_dict["Edge_Cuts"][0].reshape(-1, 2)
    min_x, max_x = board_pts[:, 0].min(), board_pts[:, 0].max()
    min_y, max_y = board_pts[:, 1].min(), board_pts[:, 1].max()
    scale = target_h_mm / float(max_y - min_y)
    lines = [
        "0", "SECTION", "2", "HEADER", "9", "$ACADVER", "1", "AC1009", "0", "ENDSEC",
        "0", "SECTION", "2", "TABLES", "0", "TABLE", "2", "LAYER", "70", str(len(layers_dict))
    ]
    layer_colors = {"Edge_Cuts": 7, "Top_Copper": 1, "Top_SolderMask": 4, "Top_Silkscreen": 2}
    for l_name in layers_dict.keys():
        lines.extend([
            "0", "LAYER", "2", str(l_name), "70", "0",
            "62", str(layer_colors.get(l_name, 7)), "6", "CONTINUOUS"
        ])
    lines.extend(["0", "ENDTAB", "0", "ENDSEC", "0", "SECTION", "2", "ENTITIES"])
    for l_name, polys in layers_dict.items():
        for poly in polys:
            pts = poly.reshape(-1, 2)
            if len(pts) < 3:
                continue
            lines.extend(["0", "POLYLINE", "8", str(l_name), "66", "1", "70", "1", "10", "0.0", "20", "0.0", "30", "0.0"])
            for pt in pts:
                lines.extend(["0", "VERTEX", "8", str(l_name), "10", f"{(pt[0] - min_x) * scale:.4f}",
                              "20", f"{(max_y - pt[1]) * scale:.4f}", "30", "0.0"])
            lines.extend(["0", "SEQEND"])
    lines.extend(["0", "ENDSEC", "0", "EOF"])
    with open(out_file, 'w', encoding='ascii') as f:
        f.write('\n'.join(lines) + '\n')
    print(f"[导出成功] DXF: {out_file}")

layers = {
    "Edge_Cuts": poly_board,
    "Top_Copper": poly_copper,
    "Top_SolderMask": poly_mask,
    "Top_Silkscreen": poly_silk
}
export_dxf(layers, OUTPUT_DXF, TARGET_MAX_DIM_MM)

os.makedirs(OUTPUT_DIR, exist_ok=True)
cv2.imwrite(os.path.join(OUTPUT_DIR, '01_Edge_Cuts.png'), raw_board)
cv2.imwrite(os.path.join(OUTPUT_DIR, '02_Top_Copper.png'), raw_copper)
cv2.imwrite(os.path.join(OUTPUT_DIR, '03_Top_SolderMask.png'), raw_mask)
cv2.imwrite(os.path.join(OUTPUT_DIR, '04_Top_Silkscreen.png'), raw_silk)
# 复合预览图(用于人工目检分层正确性): 黑底, 铜=金, 开窗=黄绿, 丝印=白
preview = np.zeros((h, w, 3), np.uint8)
preview[raw_mask > 0] = (60, 180, 90)
preview[raw_copper > 0] = (80, 170, 220)
preview[raw_silk > 0] = (240, 240, 240)
cv2.imwrite(os.path.join(OUTPUT_DIR, '00_Preview_Composite.png'), preview)
print(f"[导出成功] 分层 PNG 与合成预览已写入: ./{OUTPUT_DIR}/")
