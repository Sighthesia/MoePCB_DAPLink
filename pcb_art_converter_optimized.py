import os
import cv2
import numpy as np
from scipy.ndimage import gaussian_filter1d

# ==================== 1. 基础配置 ====================
IMAGE_PATH = 'input_file_0.jpeg'
OUTPUT_DXF = 'Reimu_ArtPCB_MeanShift_Smooth.dxf'
OUTPUT_DIR = 'PCB_Layers_PNG'
TARGET_MAX_DIM_MM = 98.0  

# ==================== 2. 图像均值漂移平坦化（核心修复） ====================
print("1. 正在加载图像并执行金字塔均值漂移平坦化（消灭非纯色描边杂色）...")
img = cv2.imread(IMAGE_PATH)
h, w = img.shape[:2]

# 背景漫水填充
mask_flood = np.zeros((h + 2, w + 2), np.uint8)
img_flood = img.copy()
for seed in [(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)]:
    cv2.floodFill(img_flood, mask_flood, seed, (0, 255, 0), loDiff=(12, 12, 12), upDiff=(12, 12, 12))
board_mask = (mask_flood[1:-1, 1:-1] != 1)

# 板边 DRC 安全间距内缩
k_edge = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (7, 7))
board_inner = cv2.erode(board_mask.astype(np.uint8), k_edge)

# 【核心武器】：金字塔均值漂移滤波，强行坍缩羽化渐变，将描边转为均匀平坦纯色
img_flat = cv2.pyrMeanShiftFiltering(img, sp=8, sr=20, maxLevel=2)
hsv_flat = cv2.cvtColor(img_flat, cv2.COLOR_BGR2HSV)
H, S, V = hsv_flat[:, :, 0], hsv_flat[:, :, 1], hsv_flat[:, :, 2]

# ==================== 3. 色彩纯化与双峰切割 ====================
print("2. 正在提取均质化后的工艺图层...")
# 基础纯化色域
mask_white  = (V >= 195) & (S < 45) & (board_inner > 0)
mask_gray   = (V >= 70) & (V < 195) & (S < 45) & (board_inner > 0)
mask_yellow = (H >= 15) & (H < 45) & (S >= 45) & (V >= 70) & (board_inner > 0)

# 鲜红铜皮主体（平坦化后界限极清晰）
mask_bright_red = ((H < 15) | (H > 165)) & (S >= 45) & (V >= 170) & (board_inner > 0)

# 构建各物理层
raw_copper = (mask_gray | mask_bright_red).astype(np.uint8) * 255
raw_mask   = (mask_gray | mask_yellow).astype(np.uint8) * 255
raw_silk   = mask_white.astype(np.uint8) * 255
raw_board  = board_mask.astype(np.uint8) * 255

# 中值滤波：彻底抹平圆弧周边的 1~2 像素抖动齿突
raw_copper = cv2.medianBlur(raw_copper, 5)
raw_mask   = cv2.medianBlur(raw_mask, 5)

# ==================== 4. 钥匙孔拓扑自动缝合算法 ====================
def bridge_polygon_with_holes(exterior_pts, holes_pts_list):
    if len(holes_pts_list) == 0:
        return exterior_pts
    current_exterior = [tuple(p) for p in exterior_pts]
    sorted_holes = sorted(holes_pts_list, key=lambda h: np.min(h[:, 0]))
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
        if depth % 2 == 0: # 实体多边形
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

print("3. 正在提取高圆度连续矢量多边形...")
poly_board  = [cv2.approxPolyDP(smooth_contour_gaussian(max(cv2.findContours(raw_board, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)[0], key=cv2.contourArea).reshape(-1, 2), sigma=2.5).astype(np.float32), 0.6, closed=True).reshape(-1, 2)]
poly_copper = extract_clean_polygons(raw_copper, min_area=25, sigma=2.0, epsilon=0.5)
poly_mask   = extract_clean_polygons(raw_mask,   min_area=25, sigma=2.0, epsilon=0.5)
poly_silk   = extract_clean_polygons(raw_silk,   min_area=15, sigma=1.2, epsilon=0.4)

# ==================== 5. DXF 与高清 PNG 分层图导出 ====================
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
                lines.extend(["0", "VERTEX", "8", str(l_name), "10", f"{(pt[0] - min_x) * scale:.4f}", "20", f"{(max_y - pt[1]) * scale:.4f}", "30", "0.0"])
            lines.extend(["0", "SEQEND"])
    lines.extend(["0", "ENDSEC", "0", "EOF"])
    with open(out_file, 'w', encoding='ascii') as f:
        f.write('\n'.join(lines) + '\n')
    print(f"[导出成功] DXF 已更新: {out_file}")

layers = {
    "Edge_Cuts": poly_board,
    "Top_Copper": poly_copper,
    "Top_SolderMask": poly_mask,
    "Top_Silkscreen": poly_silk
}
export_dxf(layers, OUTPUT_DXF, TARGET_MAX_DIM_MM)

# 同步保存超清纯色分层图
os.makedirs(OUTPUT_DIR, exist_ok=True)
cv2.imwrite(os.path.join(OUTPUT_DIR, '01_Edge_Cuts.png'), raw_board)
cv2.imwrite(os.path.join(OUTPUT_DIR, '02_Top_Copper.png'), raw_copper)
cv2.imwrite(os.path.join(OUTPUT_DIR, '03_Top_SolderMask.png'), raw_mask)
cv2.imwrite(os.path.join(OUTPUT_DIR, '04_Top_Silkscreen.png'), raw_silk)
print(f"[导出成功] 纯化后的超清 PNG 分层图已更新至: ./{OUTPUT_DIR}/")
