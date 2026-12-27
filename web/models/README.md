# 双板展示资源

使用嘉立创 EDA 专业版 4.1.128 的 Cirno_CH32V208 和 ReimuMoePCB_DAPLink 图页。原生 OBJ 装配体导出包含元件、丝印与信号层走线，启用缺失模型自动生成；同图页导出毫米制 Gerber。展示色按板型指定，不代表实物光度和阻焊色差。

在独立工作目录解包为 Cirno.obj/.mtl、Reimu.obj/.mtl，各自的 Gerber 放入 Cirno/、Reimu/。从该目录依次运行本目录下的 texture.py 和 flat.py（Gerbonara、CairoSVG、Pillow），最后用 Blender 5.3 后台执行 model.py。将两份 GLB 和两份 WebP 复制到 web/public。OBJ 材料顺序或板框改变时重新检查材质、坐标与 LED 封装中心，勿复用旧定位。

模型以毫米为单位，保留 EDA 的 Z 轴朝上，虚拟相机沿负 Z 观察。两面使用制板层合成纹理替换 OBJ 单色表面。正交视野 110 mm，Cirno 中心 (28,50)，Reimu (0,0)。Preview.tsx 中的坐标来自各 OBJ 正面 LED 元件包围盒中心，按灯链排列；LED 光斑是屏幕叠加，不作为机械尺寸或亮度测量依据。灵梦固件源文件从本仓库 reimu 的 621d468 提取，只将 rdcycle 换为宿主时钟入口，由 wasm/reimu.c 驱动每帧。
