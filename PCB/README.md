# PCB Artwork Pipeline

`cirno/`、`marisa/`、`reimu/` 使用同一个处理入口和各自的 `profiles/*.json` 配置。源图位于角色的 `generated/artwork.png`；参考图保存在 `references/`，历史脚本、分层和 DXF 保存在 `archive/`。`marisa/archive/_ai_final_layers_INVALID/` 是已标记无效的旧输出，不作为当前结果。

从任意工作目录重建全部角色：

```bash
python3 /abs/path/to/PCB/tools/convert.py --all
python3 /abs/path/to/PCB/tools/convert.py --role cirno
python3 /abs/path/to/PCB/tools/convert.py --all --max-size-mm 90
python3 -m unittest discover -s /abs/path/to/PCB/tests -v
```

`--max-size-mm` 必须满足 `0 < 值 <= 100`。默认将源图中提取出的 board bbox 最长边归一到 100 mm；这是导出归一化，不是实测尺寸。每角色的 `output/` 含五层二值 PNG、五层 SVG、五层独立 DXF、五层合并 DXF `dxf/PCB_ART_ALL_LAYERS.dxf`、合成图、图层拼图和 `metadata.json`；Cirno 另有 LED ROI 前后对照 `review.png`。SVG 与 DXF 共享图层轮廓和 board bbox/比例；DXF 使用 mm、板框左下为原点、Y 轴向上，并将孔洞作为独立闭合边界环保留。

DXF 表示的是轮廓环，不是自动填充的铜皮。导入 EDA 后，应按目标软件的方式将外环和孔洞边界构造成区域；不要把孔洞单独当作填充区域。

## 图层语义

| 文件 | 正像素（白 / 255）表示 |
|---|---|
| `01_Edge_Cuts` | 连续板体轮廓；内部不表示孔洞 |
| `02_Top_Copper` | 图像中可见的裸露金属艺术代理，不表示隐藏铜线 |
| `03_Top_SolderMask` | 阻焊开窗，等于可见铜与 FR4 开窗的并集 |
| `04_Top_Silkscreen` | 丝印图案；与开窗互斥 |
| `05_FR4_Openings` | 露出的 FR4 图案；是开窗的子集 |

LED/已知器件通过 profile 中明确记录的归一化 ROI 移除：ROI 内的底层铜艺术恢复为连续区域，不输出器件实体或反光残影。当前导出是从插画表面颜色推导的审阅用 artwork mask；隐藏铜连接、叠层、钻孔、阻抗和制造规则不可由图片验证，不声称可直接制造。

历史迁移与保留文件的 SHA-256 记录见 [`archive/MIGRATION_SHA256.txt`](archive/MIGRATION_SHA256.txt)。未来生成提示词模板见 [`prompts/bare-pcb-artwork.md`](prompts/bare-pcb-artwork.md)。
