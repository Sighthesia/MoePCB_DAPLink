# Spec Contract: MoePCB 待机固定光谱与顺时针星光

- **Created**: 2026-09-25
- **Status**: In Progress
- **Target Files/Modules**: `firmware/main.c`, `AGENTS.md`

## 1. Core Objective

将当前待机效果调整为 MoePCB 风格：基础层为几乎不可见的彩色偏白光，12 颗 LED 从指定起点到终点均分固定彩虹色谱；星光事件在其上叠加，整体以顺时针为主并偶尔反向闪动。

## 2. Hard Constraints & Negative Rules

- [x] **C-01**: 基础待机亮度约为 1%，不可恢复到当前约 10% 的亮度。
- [x] **C-02**: 基础色必须可见地带有彩色倾向，但整体观感接近白色。
- [x] **C-03**: 不改变已验证的 WS2812 800 kHz 发送时序和 `mstatus` CSR 修复。
- [x] **C-04**: 保留触摸引脚仅记录、不实现触摸输入：裙子 `PC3`、饰品 `PC2`、胸部 `PC4`、头部 `PC5`。
- [x] **C-05**: 不把构建生成的 `firmware/build/` 产物作为源码变更提交。

## 3. Atomized Acceptance Criteria

- [x] **AC-01**: 待机基础层不再使用随时间移动的全局色相；每颗 LED 的基础颜色在运行期间固定。
- [x] **AC-02**: 12 颗 LED 的基础色谱从起点到终点按 LED 数量均匀分配。
- [x] **AC-03**: 逻辑起点为左路末尾（正面右上角），逻辑终点为右路末尾（正面左上角），顺序确认为 `left[4] → left[3] → left[2] → left[1] → left[0] → right[0] → right[1] → ... → right[6]`。
- [x] **AC-04**: 星光闪烁峰值约为 10%~20%，不改变基础色谱的空间顺序。
- [x] **AC-05**: 星光衰减时间在当前基础上翻倍，目标约 480 ms。
- [x] **AC-06**: 星光事件间隔在当前基础上翻倍，目标约 800~1600 ms；事件允许向起点方向反向传播，但顺时针方向概率更高。
- [x] **AC-07**: 星光支持单颗、相邻扩散和短距离涟漪；扩散可跨越左右两路的逻辑连接处。
- [x] **AC-08**: 星光允许偶发反向闪动，但事件总体传播方向为起点到终点的顺时针方向；多次事件后触发一次独立逐灯闪烁序列。
- [x] **AC-09**: 多次星光事件后，播放一次“从起点到终点逐颗单独闪烁”的序列；该序列每颗 LED 使用其固定色谱颜色，不表现为全灯带光谱循环。
- [x] **AC-10**: 完成 `make ... check all`，并对修改文件执行 `git diff --check`。
- [ ] **AC-11**: 烧录后执行 `wchisp` 校验，结果必须为 `Verify OK`。

## 4. Edge Cases & Boundary Conditions

- 起点和终点的物理索引方向必须与板上正面位置一致；如果 `left[last..0] + right[0..last]` 与实物顺时针方向相反，应只调整映射函数，不改变颜色和星光算法。
- 事件中心位于两路连接边界时，左右相邻 LED 都应可被选中，不得发生无符号索引下溢。
- 单颗 LED 的星光峰值不得因基础色叠加而溢出 255。
- 逐颗闪烁序列结束后应自动回到固定色谱的低亮度待机层。
- 初始启动帧应先输出完整固定色谱，避免缓存中的随机值造成异常亮灯。

## 5. Execution & Verification Log

- [x] Requirements anchored
- [x] Confirm LED logical mapping and fixed-spectrum interpretation
- [x] Implementation
- [x] Automated build and source diff checks
- [ ] Firmware flash and `Verify OK`
- [ ] Manual visual verification of direction, brightness, ripple, and sweep sequence
