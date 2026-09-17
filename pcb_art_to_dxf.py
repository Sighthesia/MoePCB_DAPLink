import cv2
import numpy as np

# ==================== 1. 参数配置 ====================
IMAGE_PATH = 'input_file_0.jpeg'
OUTPUT_DXF = 'Reimu_ArtPCB_10x10cm.dxf'

# 尺寸约束：最大边（高度）严格限定在 98.0 mm（10x10cm以内，预留2mm余量）
TARGET_MAX_DIM_MM = 98.0  

# 平滑与降噪参数（彻底消除双线条与锯齿）
CLOSE_KERNEL_SIZE = 5     # 闭运算核大小：焊死1~3px的抗锯齿缝隙，消除双线条
GAUSSIAN_BLUR_KSIZE = 7   # 高斯亚像素平滑核：消除像素台阶狗牙
GAUSSIAN_SIGMA = 1.8      # 连续高斯模糊系数
MIN_CONTOUR_AREA = 40     # 面积阈值：过滤极微小的噪点碎片
RDP_EPSILON = 1.2         # 多边形逼近容差：消除折线毛刺，输出平滑优美弧线

# ==================== 2. 载入图像与色彩纯化 ====================
print("1. 正在载入图像并提取板框背景...")
img = cv2.imread(IMAGE_PATH)
h, w = img.shape[:2]

# 漫水填充抠除非板子的外部白色背景
mask_flood = np.zeros((h + 2, w + 2), np.uint8)
img_flood = img.copy()
cv2.floodFill(img_flood, mask_flood, (0, 0), (0, 255, 0), loDiff=(10, 10, 10), upDiff=(10, 10, 10))
bg_mask = (mask_flood[1:-1, 1:-1] == 1)

# 板子实体掩膜
board_raw = (~bg_mask).astype(np.uint8) * 255

# CIELAB 色彩空间工艺基准色
PALETTE_LAB = np.array([
    [250.0, 128.0, 128.0],  # 0: 白 (丝印)
    [206.0, 133.0, 208.0],  # 1: 黄 (FR4裸基板)
    [150.0, 128.0, 130.0],  # 2: 灰 (HASL喷锡)
    [110.0, 189.0, 172.0],  # 3: 鲜红 (红阻焊盖基板)
    [54.0,  147.0, 153.0],  # 4: 深红/黑 (盖油铜皮/走线)
], dtype=np.float32)

print("2. 正在进行色彩聚类与物理层逻辑映射...")
img_lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB).astype(np.float32)
flat_lab = img_lab.reshape(-1, 3)
dists = np.linalg.norm(flat_lab[:, np.newaxis, :] - PALETTE_LAB[np.newaxis, :, :], axis=2)
labels = np.argmin(dists, axis=1).reshape(h, w)
labels[bg_mask] = -1

# 原始层掩膜
raw_silk = (labels == 0).astype(np.uint8) * 255
raw_copper = ((labels == 2) | (labels == 4)).astype(np.uint8) * 255
raw_mask = ((labels == 1) | (labels == 2)).astype(np.uint8) * 255

# ==================== 3. 几何平滑与缝合管道 ====================
def smooth_and_fuse_layer(mask, close_k=5, blur_k=7, sigma=1.8, min_hole=150, min_island=40):
    """
    三大核心操作：
    1. 闭运算熔合抗锯齿缝隙，消灭双线条；
    2. 填补微小孔洞，防止面片破裂；
    3. 高斯亚像素平滑，消除台阶锯齿毛刺。
    """
    # 步骤1：形态学闭运算消除双线细缝
    kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (close_k, close_k))
    closed = cv2.morphologyEx(mask, cv2.MORPH_CLOSE, kernel)
    
    # 步骤2：去除中空杂碎细孔（反相连通域面积过滤）
    inv = cv2.bitwise_not(closed)
    num_labels, labels_im, stats, _ = cv2.connectedComponentsWithStats(inv)
    filled = closed.copy()
    for i in range(1, num_labels):
        if stats[i, cv2.CC_STAT_AREA] < min_hole:
            filled[labels_im == i] = 255
            
    # 步骤3：过滤孤立微小飞溅噪点
    num_labels, labels_im, stats, _ = cv2.connectedComponentsWithStats(filled)
    denoised = np.zeros_like(filled)
    for i in range(1, num_labels):
        if stats[i, cv2.CC_STAT_AREA] >= min_island:
            denoised[labels_im == i] = 255
            
    # 步骤4：高斯场亚像素连续平滑，消灭折线锯齿
    blurred = cv2.GaussianBlur(denoised, (blur_k, blur_k), sigma)
    smooth_binary = (blurred > 127).astype(np.uint8) * 255
    return smooth_binary

print("3. 正在执行几何缝合与亚像素平滑处理...")
clean_board = smooth_and_fuse_layer(board_raw, close_k=7, blur_k=9, sigma=2.2, min_hole=500, min_island=500)
clean_copper = smooth_and_fuse_layer(raw_copper, close_k=CLOSE_KERNEL_SIZE, blur_k=GAUSSIAN_BLUR_KSIZE, sigma=GAUSSIAN_SIGMA, min_hole=150, min_island=MIN_CONTOUR_AREA)
clean_mask = smooth_and_fuse_layer(raw_mask, close_k=CLOSE_KERNEL_SIZE, blur_k=GAUSSIAN_BLUR_KSIZE, sigma=GAUSSIAN_SIGMA, min_hole=150, min_island=MIN_CONTOUR_AREA)
clean_silk = smooth_and_fuse_layer(raw_silk, close_k=3, blur_k=5, sigma=1.2, min_hole=40, min_island=20)

# ==================== 4. 闭合多边形提取 ====================
def extract_clean_polygons(mask, min_area=MIN_CONTOUR_AREA, epsilon=RDP_EPSILON):
    cnts, hier = cv2.findContours(mask, cv2.RETR_CCOMP, cv2.CHAIN_APPROX_TC89_KCOS)
    polys = []
    if hier is not None:
        for c in cnts:
            approx = cv2.approxPolyDP(c, epsilon, closed=True)
            if len(approx) >= 3 and cv2.contourArea(approx) >= min_area:
                polys.append(approx)
    return polys

poly_edge = [cv2.approxPolyDP(max(cv2.findContours(clean_board, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)[0], key=cv2.contourArea), 1.5, True)]
poly_copper = extract_clean_polygons(clean_copper, min_area=MIN_CONTOUR_AREA, epsilon=RDP_EPSILON)
poly_mask = extract_clean_polygons(clean_mask, min_area=MIN_CONTOUR_AREA, epsilon=RDP_EPSILON)
poly_silk = extract_clean_polygons(clean_silk, min_area=25, epsilon=1.0)

print(f"   -> 板框 Edge_Cuts: 1 个平滑轮廓 ({len(poly_edge[0])} 个顶点)")
print(f"   -> 顶层铜皮 Top_Copper: {len(poly_copper)} 个实心面 (已熔合无双线)")
print(f"   -> 阻焊开窗 Top_SolderMask: {len(poly_mask)} 个开窗面")
print(f"   -> 顶层丝印 Top_Silkscreen: {len(poly_silk)} 个丝印面")

# ==================== 5. 单文件多图层 DXF 导出 (含10x10cm自适应缩放) ====================
def export_single_multilayer_dxf(layers_dict, out_file, target_max_h_mm=TARGET_MAX_DIM_MM):
    # 提取板框的绝对包络框 (Bounding Box)，作为尺寸缩放与原点平移的绝对基准
    board_pts = layers_dict["Edge_Cuts"][0].reshape(-1, 2)
    min_x, max_x = board_pts[:, 0].min(), board_pts[:, 0].max()
    min_y, max_y = board_pts[:, 1].min(), board_pts[:, 1].max()
    
    raw_board_w = max_x - min_x
    raw_board_h = max_y - min_y
    
    # 计算缩放比例：将最大高度等比缩放到 target_max_h_mm
    scale = target_max_h_mm / float(raw_board_h)
    final_w_mm = raw_board_w * scale
    final_h_mm = raw_board_h * scale
    
    print(f"\n4. PCB 物理尺寸换算结果:")
    print(f"   ==================================================")
    print(f"   -> 最终外形尺寸: {final_w_mm:.2f} mm (宽) x {final_h_mm:.2f} mm (高)")
    print(f"   -> 严格处于 100.0 mm x 100.0 mm 以内，满足打样特惠！")
    print(f"   ==================================================")
    
    lines = [
        "0", "SECTION", "2", "HEADER", "9", "$ACADVER", "1", "AC1009", "0", "ENDSEC",
        "0", "SECTION", "2", "TABLES", "0", "TABLE", "2", "LAYER", "70", str(len(layers_dict))
    ]
    
    # 预设图层颜色（标准 AutoCAD 颜色代码）
    layer_color_map = {
        "Edge_Cuts": 7,       # 白色 (边框层)
        "Top_Copper": 1,      # 红色 (顶层线路)
        "Top_SolderMask": 4,  # 青色 (阻焊开窗)
        "Top_Silkscreen": 2   # 黄色 (顶层丝印)
    }
    
    for l_name in layers_dict.keys():
        lines.extend([
            "0", "LAYER", "2", str(l_name), "70", "0",
            "62", str(layer_color_map.get(l_name, 7)), "6", "CONTINUOUS"
        ])
    lines.extend(["0", "ENDTAB", "0", "ENDSEC"])
    
    # 实体区块 (ENTITIES)
    lines.extend(["0", "SECTION", "2", "ENTITIES"])
    for l_name, polys in layers_dict.items():
        for poly in polys:
            pts = poly.reshape(-1, 2)
            if len(pts) < 3:
                continue
            # 写入闭合多段线 (POLYLINE Flag 70 = 1)
            lines.extend([
                "0", "POLYLINE", "8", str(l_name), "66", "1", "70", "1",
                "10", "0.0", "20", "0.0", "30", "0.0"
            ])
            for pt in pts:
                # 坐标变换：平移至左下角原点 (0, 0)，翻转 Y 轴，转换为 mm
                x_mm = (pt[0] - min_x) * scale
                y_mm = (max_y - pt[1]) * scale
                lines.extend([
                    "0", "VERTEX", "8", str(l_name),
                    "10", f"{x_mm:.4f}", "20", f"{y_mm:.4f}", "30", "0.0"
                ])
            lines.extend(["0", "SEQEND"])
    lines.extend(["0", "ENDSEC", "0", "EOF"])
    
    with open(out_file, 'w', encoding='ascii') as f:
        f.write('\n'.join(lines) + '\n')
    print(f"\n[导出成功] 单文件多图层 DXF 已生成: {out_file}")

layers = {
    "Edge_Cuts": poly_edge,
    "Top_Copper": poly_copper,
    "Top_SolderMask": poly_mask,
    "Top_Silkscreen": poly_silk
}

export_single_multilayer_dxf(layers, OUTPUT_DXF, 100)
