# PCB Artwork Pipeline

`cirno/`、`marisa/`、`reimu/` 使用同一个处理入口和各自的 `profiles/*.json` 配置。源图位于角色的 `generated/artwork.png`；参考图保存在 `references/`，历史脚本、分层和 DXF 保存在 `archive/`。`marisa/archive/_ai_final_layers_INVALID/` 是已标记无效的旧输出，不作为当前结果。

从任意工作目录重建全部角色：

```bash
python3 /abs/path/to/PCB/tools/convert.py --all
python3 /abs/path/to/PCB/tools/convert.py --role cirno
python3 /abs/path/to/PCB/tools/convert.py --all --max-size-mm 90
python3 -m unittest discover -s /abs/path/to/PCB/tests -v
```

依赖：`opencv-python`（`cv2`）、`numpy`，以及 **`potrace` 1.16 CLI 必须在 `PATH` 上**（`--backend geojson`；缺失时 `vector_loops()` 直接报错，不会退回像素阶梯轮廓）。

`--max-size-mm` 必须满足 `0 < 值 <= 100`。默认将源图中提取出的 board bbox 最长边归一到 100 mm；这是导出归一化，不是实测尺寸。每角色的 `output/` 含五层二值 PNG、五层 SVG、五层独立 DXF、五层合并 DXF `dxf/PCB_ART_ALL_LAYERS.dxf`、合成图、图层拼图和 `metadata.json`；Cirno 另有 LED ROI 前后对照 `review.png`。SVG 与 DXF 共享图层轮廓和 board bbox/比例；DXF 使用 mm、板框左下为原点、Y 轴向上，并将孔洞作为独立闭合边界环保留。三个角色各有一张 `vector_review.png`：按检测到的圆形特征与轮廓极值取真实图块，同一图块内红色是原像素轮廓（cv2）、蓝色是 Potrace 平滑环，x3 放大叠加，用于肉眼核对平滑效果。

SVG 与 DXF 共用同一组 Potrace 轮廓顶点（`dxf_document()` 只做坐标系与缩放换算），所以两者形状逐点一致，不存在 DXF 单独重采样。

## 矢量描画（Potrace）

轮廓来自 [Potrace](https://potrace.sourceforge.net/) 1.16（算法见 Peter Selinger, *Potrace: a polygon-based tracing algorithm*, <https://potrace.sourceforge.net/potrace.pdf>），CLI 后端 `--backend geojson`，参数固定在 `convert.py` 的 `VECTOR_TRACE` 里，并原样写进每份 `metadata.json`：

| 参数 | 值 | 作用 |
|---|---|---|
| `--turdsize` | `0` | 关闭 Potrace 的额外小区域删除；小孔、薄线与嵌套岛仍需回归检查 |
| `--alphamax` | `0.8` | 角点阈值。偏低偏尖（星芒、冰翼），偏高更圆钝；0.8 保留尖角同时平滑曲线 |
| `--opttolerance` | `0.2` px | 拟合内部的曲线优化阈值，**不是**导出折线的几何误差承诺 |
| `--turnpolicy` | `black` | 对角歧义朝前景解。默认 `minority` 会把只在台阶角上对角相连的轮廓拆成一堆掩码里并不存在的碎片环（reimu `01_Edge_Cuts`：1 个连通域→ 10 个环） |

坐标约定：Potrace GeoJSON 后端以像素**边界**给出 x，y 是 `height - y_image`（Y 向上）。`vector_loops()` 立刻翻回掩码像素坐标（`y = height - y_geojson`），因此轮廓覆盖 `[0, width] × [0, height]`，板框最长边正好落在 bbox 边上；DXF 侧再用 `height - y` 变回 Y 向上的 CAD 坐标系。

⚠️ **拟合局限（不在别处声称更好）**：

- GeoJSON 后端输出的是 Potrace 拟合曲线的**固定细分**多边形（顶点由曲线角点/直段决定），坐标受 `--unit` 默认 `10` 限制量化到 0.1 px。它不是“按某个弦容差自适应细分”，所以 `metadata.json` 不记录弦公差，也不提供该承诺。
- 在 852–1062 px 的板框尺度上实测（circle r=42 与真实图层曲线对其自身 Bézier 的偏差）：曲线到折线最大偏差约 0.15–0.33 px（cirno edge 0.152 px / `02_Top_Copper` 0.328 px；铜层数值测于只含裸露金属的旧掩膜，并入掩膜色铜后尚未重测），即约 0.01–0.02 mm。
- 二值化输入没有抗锯齿信息，Potrace 对阶梯边界做拟合，不能恢复原图未记录的形状。验收结合 `vector_review.png`、几何回归与下游软件导入结果。
- 回归检查要求输出闭合环数等于原掩膜的连通分量数与孔洞数之和，并检查嵌套小孔、尖角及翼间开窗。**环数一致是必要检查，不能单独证明所有区域的拓扑、包含关系或自交情况完全不变。**
- 面积重合应使用像素中心对齐的超采样回填测量，不能仅由边缘像素差异推断细线消失。当前三套输出经 8x 回填测得 IoU 均值约 0.9847、最低约 0.9514；这些数值衡量整体形状接近程度，不保证逐个细结构完全相同。
- ⚠️ **不要用 `cv2.fillPoly` 直接填像素边界坐标来测 IoU**：`fillPoly` 把顶点当像素角点，坐标 0..W 的像素边界数据会被整体偏移半个像素，细结构上会把误差放大成假结论（同一份数据会测出均值 0.944/最低 0.839）。正确做法是在 ≥8x 超采样上 fill 再取像素中心（`x+0.5`）降采样。
- 拟合可能使窄缝两侧的非相邻边界相切。没有横穿式线段相交，并不代表多边形严格简单或能被所有布尔引擎接受。当前 Reimu 板框存在此类相切，尚未在 KiCad 中验证；用于制造前需要在目标 EDA 检查相切处的有效性及间距。
- Cirno 四翼间开窗（profile 的 4 个 `fixed_samples_px`）在重建栅格上 **4/4 保持开启**（局部 3×3 占比 ≥0.89），LED ROI 清除也不回退。

DXF 表示的是轮廓环，不是自动填充的铜皮。导入 EDA 后，应按目标软件的方式将外环和孔洞边界构造成区域；不要把孔洞单独当作填充区域。

## 图层语义

| 文件 | 正像素（白 / 255）表示 |
|---|---|
| `01_Edge_Cuts` | 连续板体轮廓；内部不表示孔洞 |
| `02_Top_Copper` | 可见金属艺术 + 阻焊下的铜（掩膜色区域）；仍不表示隐藏铜连接或布线 |
| `03_Top_SolderMask` | 阻焊开窗，等于裸露金属与裸露 FR4 的并集 |
| `04_Top_Silkscreen` | 丝印图案；与开窗互斥 |
| `05_FR4_Openings` | 露出的 FR4 图案；是开窗的子集 |

Cirno 的亮蓝（`#075AA0`）表示阻焊覆盖在铜上：计入 `02_Top_Copper`，但**不计入** `03_Top_SolderMask` 的开窗。暗蓝描边（`#032B50`）仍是阻焊下的裸露 FR4，不属于铜层。因此“铜层”不等于“开窗”：铜层多出阻焊下的铜，开窗只等于裸露金属与裸露 FR4 的并集。即便如此，`02_Top_Copper` 仍是从插画颜色推导的可见艺术代理，**不代表隐藏铜连接、布线或电气连通性**。

LED/已知器件通过 profile 中明确记录的归一化 ROI 移除：ROI 内的底层铜艺术恢复为连续区域，不输出器件实体或反光残影。当前导出是从插画表面颜色推导的审阅用 artwork mask；隐藏铜连接、叠层、钻孔、阻抗和制造规则不可由图片验证，不声称可直接制造。

### 插画与实物不一致时的 motif 规则

插画颜色不代表插画作者的材质意图时（例：某处画成“深色带 + 白色齿”，而它应导出为“阻焊下的裸 FR4 + 裸 FR4 开窗齿”），这类位置在 profile 的 `motif_rules` 里显式声明：归一化 ROI、带区当前所属的颜色类别、带区导出后的材质（写 `null` 表示保持在原类别，即阻焊盖裸 FR4）、以及被带区外轮廓包住的白色的材质。可选的 `link_strip_half_px` + `outward` 会在这些形状沿声明的外向方向的最深处补一条细条，把它们连成一个整体的“齿梳”开窗；不声明则保持分离的块。处理顺序是：带区（若声明了材质）从原类别移出、包住的白像素从丝印移出；之后再走统一的 `copper/opening` 组装。规则只在声明的 ROI 内生效，且要求包住的形状是多个连通块（少于 2 个直接报错，避免 ROI 写错却静默通过）。也可用 `opening_mask` 指定一张与源图同尺寸、已配准的 0/255 PNG，直接提供单片无孔的开窗轮廓。它取代原本包住的白色图案，白色图案余下的区域回归带区材质。掩膜须在 ROI 的板内，且避开铜层和其他丝印。`hem_review.png` 是对照图。

### 极小噪点清理

`cleanup.thin_area_max_px` + `cleanup.thin_max_dimension_px` 删除“面积很小且最窄边 ≤2px”的 1–2px 宽 JPEG 边缘碎片；细长笔触因面积超限而保留。丝印层默认不清，只有 profile 里写了 `cleanup_silk: true` 才清——有些画稿本身带大量小于 6px 的白色点缀，无条件清会成百上千地删掉真实细节。

历史迁移与保留文件的 SHA-256 记录见 [`archive/MIGRATION_SHA256.txt`](archive/MIGRATION_SHA256.txt)。未来生成提示词模板见 [`prompts/bare-pcb-artwork.md`](prompts/bare-pcb-artwork.md)。
