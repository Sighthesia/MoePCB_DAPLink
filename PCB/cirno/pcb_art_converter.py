import os
import cv2
import ezdxf
import numpy as np
from sklearn.cluster import KMeans

# ================= 核心参数配置 =================
INPUT_IMAGE = "cirno.png"  # 输入图片路径
OUTPUT_DIR = "pcb_output_smooth"  # 输出目录
TARGET_TOTAL_HEIGHT_MM = 88.0  # 整体板框高度 (mm)
BORDER_MARGIN_MM = 2.5  # 板框外扩边距 (mm)

# --- 平滑度与防断线核心调节项 ---
UPSCALE_FACTOR = 3  # 超采样倍率 (3x 能提供亚像素平滑度)
SMOOTH_ITERATIONS = 2  # Chaikin 曲线细分平滑次数 (1~3，越大越圆滑，2 最均衡)
APPROX_EPSILON = 0.25  # 轮廓简化阈值 (越小细节越丰富、越不容易变六边形)
LINE_BRIDGE_SIZE = 3  # 细线缝合内核大小 (奇数：3 或 5，越大连通性越强)

# 颜色层定义 (对应 PCB 工艺)
LAYER_CONFIG = {
    "EDGE_CUTS": {"name": "00_Edge_Cuts", "color": 3},  # 板框
    "SILKSCREEN": {"name": "01_Silkscreen_White", "color": 7},  # 丝印 (白)
    "HASL_MASK": {"name": "02_Soldermask_Open_Tin", "color": 8},  # 开窗喷锡 (灰)
    "NO_COPPER": {"name": "03_No_Copper_Base", "color": 5},  # 无铜区 (蓝)
    "COPPER_MASKED": {
        "name": "04_Copper_Under_Mask",
        "color": 4,
    },  # 盖阻焊铜皮线稿 (黑)
}


def chaikin_smooth(points, iterations=2):
    """
    Chaikin 拐角细分平滑算法
    将粗糙的多边形折线平滑为优雅的流线形曲线（彻底解决圆变六边形问题）
    """
    if len(points) < 3:
        return points

    pts = np.array(points, dtype=np.float32)
    for _ in range(iterations):
        new_pts = []
        n = len(pts)
        for i in range(n):
            p0 = pts[i]
            p1 = pts[(i + 1) % n]
            # 1/4 和 3/4 处切角插值
            q = 0.75 * p0 + 0.25 * p1
            r = 0.25 * p0 + 0.75 * p1
            new_pts.append(q)
            new_pts.append(r)
        pts = np.array(new_pts)
    return pts


def smooth_mask_edges(mask, blur_ksize=5):
    """通过高斯模糊与二值化去除像素锯齿台阶"""
    blurred = cv2.GaussianBlur(mask, (blur_ksize, blur_ksize), 0)
    _, smoothed = cv2.threshold(blurred, 127, 255, cv2.THRESH_BINARY)
    return smoothed


def preprocess_and_segment(image_path):
    """读取、超分辨率放大、去噪并聚类 4 色"""
    img_bgr = cv2.imread(image_path, cv2.IMREAD_UNCHANGED)
    if img_bgr is None:
        raise FileNotFoundError(f"无法读取图片: {image_path}")

    # 1. 超分辨率缩放 (Lanczos 插值生成亚像素平滑边缘)
    h_orig, w_orig = img_bgr.shape[:2]
    new_w = w_orig * UPSCALE_FACTOR
    new_h = h_orig * UPSCALE_FACTOR
    img_bgr = cv2.resize(img_bgr, (new_w, new_h), interpolation=cv2.INTER_LANCZOS4)

    h, w = img_bgr.shape[:2]

    # 2. 前景 Mask 提取
    if img_bgr.shape[2] == 4:
        alpha = img_bgr[:, :, 3]
        fg_mask = alpha > 30
        rgb = img_bgr[:, :, :3]
    else:
        gray = cv2.cvtColor(img_bgr, cv2.COLOR_BGR2GRAY)
        _, fg_tmp = cv2.threshold(gray, 250, 255, cv2.THRESH_BINARY_INV)
        fg_mask = fg_tmp > 0
        rgb = img_bgr

    # 3. 保边滤波消除色块杂色
    rgb_filtered = cv2.bilateralFilter(rgb, d=5, sigmaColor=50, sigmaSpace=50)

    # 4. CIELAB 色彩空间 4 聚类
    lab = cv2.cvtColor(rgb_filtered, cv2.COLOR_BGR2Lab)
    fg_pixels = lab[fg_mask]

    kmeans = KMeans(n_clusters=4, random_state=42, n_init=5)
    labels = kmeans.fit_predict(fg_pixels)
    centers = kmeans.cluster_centers_

    indices = list(range(4))
    # 黑 (亮度最低)
    black_idx = min(indices, key=lambda i: centers[i][0])
    indices.remove(black_idx)
    # 白 (亮度最高)
    white_idx = max(indices, key=lambda i: centers[i][0])
    indices.remove(white_idx)
    # 蓝 (b 分量最负)
    blue_idx = min(indices, key=lambda i: centers[i][2])
    indices.remove(blue_idx)
    # 灰 (中间灰色)
    grey_idx = indices[0]

    masks = {
        "COPPER_MASKED": np.zeros((h, w), dtype=np.uint8),
        "SILKSCREEN": np.zeros((h, w), dtype=np.uint8),
        "NO_COPPER": np.zeros((h, w), dtype=np.uint8),
        "HASL_MASK": np.zeros((h, w), dtype=np.uint8),
    }

    masks["COPPER_MASKED"][fg_mask] = (labels == black_idx).astype(np.uint8) * 255
    masks["SILKSCREEN"][fg_mask] = (labels == white_idx).astype(np.uint8) * 255
    masks["NO_COPPER"][fg_mask] = (labels == blue_idx).astype(np.uint8) * 255
    masks["HASL_MASK"][fg_mask] = (labels == grey_idx).astype(np.uint8) * 255

    # 5. 防断线与平滑处理
    # 对线稿（黑）使用闭运算 (Close) 连接断线，杜绝开运算造成的细线抹除！
    close_kernel = cv2.getStructuringElement(
        cv2.MORPH_ELLIPSE, (LINE_BRIDGE_SIZE, LINE_BRIDGE_SIZE)
    )
    masks["COPPER_MASKED"] = cv2.morphologyEx(
        masks["COPPER_MASKED"], cv2.MORPH_CLOSE, close_kernel
    )

    # 对所有 Mask 执行高斯边缘平滑
    for key in masks:
        masks[key] = smooth_mask_edges(masks[key], blur_ksize=5)

    return masks, fg_mask, (h, w)


def generate_board_outline(fg_mask, border_margin_px):
    """生成平滑外扩板框"""
    radius = max(1, int(border_margin_px))
    kernel = cv2.getStructuringElement(
        cv2.MORPH_ELLIPSE, (radius * 2 + 1, radius * 2 + 1)
    )
    dilated = cv2.dilate(fg_mask.astype(np.uint8) * 255, kernel)
    return smooth_mask_edges(dilated, blur_ksize=7)


def extract_smooth_contours(mask):
    """提取轮廓并执行高阶平滑曲线生成"""
    contours, hierarchy = cv2.findContours(
        mask, cv2.RETR_CCOMP, cv2.CHAIN_APPROX_TC89_KCOS
    )
    final_polygons = []
    for cnt in contours:
        if cv2.contourArea(cnt) < 15:  # 滤除超微噪点
            continue

        # 1. 采用小 epsilon 提取基础形状，保留真实弧度
        approx = cv2.approxPolyDP(cnt, APPROX_EPSILON * UPSCALE_FACTOR, True)
        if len(approx) < 3:
            continue

        pts = approx.reshape(-1, 2)

        # 2. Chaikin 算法细分插值，消除折线与六边形
        smoothed_pts = chaikin_smooth(pts, iterations=SMOOTH_ITERATIONS)
        final_polygons.append(smoothed_pts)

    return final_polygons


def export_to_dxf(all_layer_contours, img_h, scale_factor):
    """缩放并导出 CAD/PCB 友好的 LWPOLYLINE 矢量 DXF"""
    os.makedirs(OUTPUT_DIR, exist_ok=True)

    # 1. 统一多图层 DXF
    unified_doc = ezdxf.new("R2010")
    unified_msp = unified_doc.modelspace()
    for key, cfg in LAYER_CONFIG.items():
        unified_doc.layers.add(cfg["name"], color=cfg["color"])

    for key, contours in all_layer_contours.items():
        cfg = LAYER_CONFIG[key]
        layer_name = cfg["name"]

        # 独立图层 DXF
        single_doc = ezdxf.new("R2010")
        single_msp = single_doc.modelspace()

        for poly in contours:
            pts_mm = []
            for pt in poly:
                # 坐标变换：像素 -> 毫米，Y 轴向下翻转为向上
                x_mm = float(pt[0] * scale_factor)
                y_mm = float((img_h - pt[1]) * scale_factor)
                pts_mm.append((x_mm, y_mm))

            unified_msp.add_lwpolyline(
                pts_mm, close=True, dxfattribs={"layer": layer_name}
            )
            single_msp.add_lwpolyline(pts_mm, close=True)

        single_doc.saveas(os.path.join(OUTPUT_DIR, f"{layer_name}.dxf"))

    unified_path = os.path.join(OUTPUT_DIR, "PCB_ART_ALL_LAYERS.dxf")
    unified_doc.saveas(unified_path)
    print(f"\n[✔] 处理完毕！")
    print(f" -> 统一多图层文件: {unified_path}")
    print(f" -> 独立分层目录:   {OUTPUT_DIR}/")


def main():
    print(">>> [1/4] 进行 3x 超分辨率采样与保边滤波...")
    masks, fg_mask, (h, w) = preprocess_and_segment(INPUT_IMAGE)

    y_indices, _ = np.where(fg_mask > 0)
    bbox_h = y_indices.max() - y_indices.min()
    scale_estimate = TARGET_TOTAL_HEIGHT_MM / bbox_h
    border_margin_px = BORDER_MARGIN_MM / scale_estimate

    print(">>> [2/4] 生成高阶平滑板框 (Edge.Cuts)...")
    edge_mask = generate_board_outline(fg_mask, border_margin_px)
    masks["EDGE_CUTS"] = edge_mask

    y_edge, _ = np.where(edge_mask > 0)
    final_total_h_px = y_edge.max() - y_edge.min()
    final_scale = TARGET_TOTAL_HEIGHT_MM / final_total_h_px

    print(
        f">>> [3/4] 执行 Chaikin 曲线细分平滑 (平滑等级: {SMOOTH_ITERATIONS})..."
    )
    all_contours = {}
    for key, mask in masks.items():
        all_contours[key] = extract_smooth_contours(mask)

    print(">>> [4/4] 导出等比 88mm 矢量 DXF 文件...")
    export_to_dxf(all_contours, h, final_scale)


if __name__ == "__main__":
    main()
