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
img_flat = cv2.pyrMeanShiftFiltering(img, sp=10, sr=25, maxLevel=3)
hsv = cv2.cvtColor(img_flat, cv2.COLOR_BGR2HSV)
Hc, Sc, Vc = hsv[:, :, 0].astype(int), hsv[:, :, 1].astype(int), hsv[:, :, 2].astype(int)

# 木纹桌面: 橙色色调、高饱和。用"非木纹"最大连通域 + 孔洞填充得到板轮廓
print("2. 分割木纹背景，提取板轮廓...")
wood = ((Hc >= 4) & (Hc <= 20) & (Sc >= 55)).astype(np.uint8)
wood = cv2.morphologyEx(wood, cv2.MORPH_CLOSE, np.ones((15, 15), np.uint8))
wood = cv2.morphologyEx(wood, cv2.MORPH_OPEN, np.ones((9, 9), np.uint8))
n_lab, lab = cv2.connectedComponents(1 - wood, connectivity=4)
best_id, best_area = 0, 0
for i in range(1, n_lab):
    a = int((lab == i).sum())
    if a > best_area:
        best_area, best_id = a, i
board = ((lab == best_id) * 255).astype(np.uint8)
board = cv2.morphologyEx(board, cv2.MORPH_CLOSE, np.ones((9, 9), np.uint8))
board = cv2.morphologyEx(board, cv2.MORPH_OPEN, np.ones((5, 5), np.uint8))
cnts, _ = cv2.findContours(board, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
board_cnt = max(cnts, key=cv2.contourArea)
board = np.zeros((h, w), np.uint8)
cv2.drawContours(board, [board_cnt], -1, 255, -1)

# 板边 DRC 安全间距内缩(与 reimu 版一致)
k_edge = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (7, 7))
board_inner = cv2.erode(board, k_edge)

# ==================== 3. 板内光照归一化 ====================
# 实拍照片板面亮度不均(阴影/高光)，先除以局部亮度场再分阈值
print("3. 板内光照归一化(消除阴影/高光造成的阈值漂移)...")
sel_f = (board > 0).astype(np.float32)
Vb = cv2.blur(Vc.astype(np.float32) * sel_f, (151, 151)) / np.maximum(cv2.blur(sel_f, (151, 151)), 1e-3)
Vnorm = np.clip(Vc / np.maximum(Vb, 1) * 180.0, 0, 255).astype(np.uint8)
Hn, Sn = Hc, Sc  # 色调/饱和度不归一化，只用 V

# ==================== 4. 色彩分层 ====================
print("4. 提取工艺图层...")
inb = board_inner > 0

# 黑色阻焊油墨: 归一化后仍暗的蓝黑色调区域
mask_ink = (Vnorm < 118) & (Hn >= 70) & inb
# 鲜红铜皮主体已不存在，改为: 裸铜金属区(暖色低饱和较亮) 与 黑色油墨区 之外的暖色金属
# 铜层 = 裸铜金属区，但 FR4 开窗也是暖色，必须先扣掉(金皮/头发阴影饱和度略低,
# 若与 FR4 重叠则以 FR4 优先——铜层失去的部分由开窗层包含，工艺上等价于开窗露铜)
mask_copper_metal = (Hn >= 6) & (Hn <= 42) & (Sn < 55) & (Vnorm >= 152) & inb
# 阻焊开窗露出的黄绿色 FR4: 以高饱和黄绿核心为种子区域生长(挂件金皮/头发阴影
# 也是暖色但饱和度更低，纯 S 阈值会把它们误收进来)
seed_fr4 = (Hn >= 20) & (Hn <= 32) & (Sn >= 88) & (Vnorm >= 120) & inb
seed_d = cv2.dilate(seed_fr4.astype(np.uint8), np.ones((9, 9), np.uint8)) > 0
mask_fr4 = (Hn >= 14) & (Hn <= 45) & (Sn >= 55) & seed_d & inb
# 白色丝印: 蓝白色调(冷色)、较亮——白裙/蝴蝶结/脸部
mask_silk_white = (Hn >= 80) & (Hn <= 135) & (Vnorm >= 178) & (Sn < 75) & inb

# 物理层定义与 reimu 版对齐:
#   Top_Copper      = 裸铜金属区(扣掉 FR4 与丝印)
#   Top_SolderMask  = 阻焊开窗(FR4 黄绿区) + 铜层
#   Top_Silkscreen  = 白色丝印
#   Edge_Cuts       = 板轮廓
raw_copper = (mask_copper_metal & ~mask_fr4 & ~mask_silk_white & ~mask_ink).astype(np.uint8) * 255

# 剩余像素兑底归类：阴影里的暗 FR4、脸部边缘的丝印阴影等，避免层内空洞
# 暖色高饱和(S>=88)→开窗；暖色中饱和且亮(V>=160)→铜(挂件金皮/头发阴影)；
# 暖色中饱和但暗→开窗(阴影里的 FR4)；亮中性→铜；亮冷色→丝印；其余保持油墨
# ⚠️ 挂件金皮与 FR4 色彩统计重叠(S/V 都交叠)，仅靠饱和度阈值近似分离；
# 挂件内部阴影格误入开窗层可接受(工艺上开窗层含铜区不影响 DRC)
warm_leftover = (Hn >= 14) & (Hn <= 45) & (Sn >= 55) & inb
warm_to_fr4 = warm_leftover & ((Sn >= 82) | (Vnorm < 160))
warm_to_copper = warm_leftover & ~warm_to_fr4
neutral_leftover = (Hn >= 6) & (Hn <= 42) & (Sn < 55) & (Vnorm >= 152) & inb
cool_leftover = (Hn >= 80) & (Hn <= 135) & (Vnorm >= 178) & (Sn < 75) & inb
mask_fr4 = mask_fr4 | (warm_to_fr4 & ~mask_ink & ~mask_silk_white)
mask_copper_metal = mask_copper_metal | ((warm_to_copper | neutral_leftover) & ~mask_fr4 & ~mask_silk_white & ~mask_ink)
mask_silk_white = mask_silk_white | (cool_leftover & ~mask_ink)

# 挂件局部强制归铜：挂件金皮与 FR4 色彩不可分，但位置已知(图中左侧八边形挂件)，
# 框内全部暖色区(含阴影格)归铜、从开窗层剔除；中央白色 LED 仍归丝印
charm_box = (slice(470, 620), slice(70, 200))
charm_fix = np.zeros(board.shape, bool)
charm_fix[charm_box] = True
charm_warm = ((Hn >= 14) & (Hn <= 45) & (Sn >= 55) & (Vnorm >= 110)
              & charm_fix & ~mask_ink & ~mask_silk_white)
mask_fr4 &= ~(charm_warm | (mask_fr4 & charm_fix & ((Hn >= 14) & (Hn <= 45) & (Sn >= 55))))
mask_copper_metal |= charm_warm
raw_copper = (mask_copper_metal & ~mask_fr4 & ~mask_silk_white & ~mask_ink).astype(np.uint8) * 255
raw_mask = (mask_fr4 | raw_copper).astype(np.uint8) * 255
raw_silk = (mask_silk_white & ~mask_ink).astype(np.uint8) * 255
raw_board = board
raw_copper = cv2.medianBlur(raw_copper, 5)
raw_mask = cv2.medianBlur(raw_mask, 5)
raw_silk = cv2.medianBlur(raw_silk, 5)

# 清除各层小噪点(照片噪声产生的碎斑)
def drop_small(mask_u8, min_area):
    n, l, stats, _ = cv2.connectedComponentsWithStats(mask_u8, connectivity=8)
    out = np.zeros_like(mask_u8)
    for i in range(1, n):
        if stats[i, cv2.CC_STAT_AREA] >= min_area:
            out[l == i] = 255
    return out

raw_copper = drop_small(raw_copper, 60)
raw_silk = drop_small(raw_silk, 60)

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
poly_board = [cv2.approxPolyDP(
    smooth_contour_gaussian(board_cnt.reshape(-1, 2), sigma=2.5).astype(np.float32),
    0.6, closed=True).reshape(-1, 2)]
poly_copper = extract_clean_polygons(raw_copper, min_area=60, sigma=2.0, epsilon=0.5)
poly_mask = extract_clean_polygons(raw_mask, min_area=60, sigma=2.0, epsilon=0.5)
poly_silk = extract_clean_polygons(raw_silk, min_area=40, sigma=1.2, epsilon=0.4)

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
