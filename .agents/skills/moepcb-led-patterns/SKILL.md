---
name: moepcb-led-patterns
description: Design and implement MoePCB-style LED animation for the MoePCB boards (Fraduino/Cirduino/Hinaduino/Tensuino/Pachoulino/Mariduino/Yukarino) and for this repo's CH32V208 WS2812 firmware. Use when adding, changing, or reviewing LED effects, light patterns, phase/color-wave animation, breathing, rainbow, spark, meter, mood overlays, brightness levels, or touch/IR-driven lighting in firmware/dap/led_animation.c, or when asked to "add a light effect", "change the animation", "make the LEDs do X", or to match MoePCB's look. Also use when diagnosing "the animation looks wrong / a segment doesn't move / colors are garbage".
---

# MoePCB LED 样式范式

萌基板（MoePCB）官方库与 11 个示例（`docs/ref/MoePCB/`，MIT，Copyright 2023 Mizuhasi Yukkie）共用的光效设计范式。
本仓库的 `firmware/dap/led_animation.c` 已在复刻其中一部分。

> **还原优先。** 与官方不一致时，先按官方实现复刻（**包括官方的怪癖**——写反的分支、被截断的 `random(210,330)`、
> 未生效的注释意图，见 `style-catalog.md` §D 与本文件末的坑位）。要偏离时**显式标注"有意的偏离"**并写清理由，
> 不要静默"修正"官方。文档里每个数值都应能对回 `docs/ref/MoePCB/src/MoePCB.cpp` 或某个示例的行号。

## 核心模型

**每个样式函数只往 H/S/V 三个目标值写数；整条灯带的流动感全部来自"给每颗灯传不同相位"；交互、亮度档位、情绪是叠加在样式之上的全局层，永不写进样式里。**

分两层值，缺一不可：

| 层 | 变量 | 谁写 | 求解方式 |
|---|---|---|---|
| 指令值（目标） | `H[i] S[i] V[i]` | 样式函数 | 随时覆盖 |
| 实际值（送 LED） | `H_raw[i] S_raw[i] V_raw[i]` | `update()` | 追従指令值 |

`update()` 每帧的追従规则（这是所有视觉手感的来源，改它等于改整个观感）：

- **H 硬切**：`H_raw = H`，无插值 → 色相瞬变。想平滑必须自己在 H 上给三角波。
- **S 缓变**：每帧追 10%。
- **V 缓变**：每帧追 1/30；**但 `V_raw < 16` 时改用 ±0.5/帧固定步进**——防止暗端被比例收敛拖成死黑。
- 归一化到一圈后 HSV→RGB 送出。

推论：想让某颗灯**立刻炸亮**，样式必须直写 `V_raw`（库的 `breath`/`masterspark`/`marisa_twinkle` 都这么做）；只想**慢慢淡出**，只写 `V`。

## 工作流

按顺序做，不要跳步：

1. **先画走线顺序表。** 所有示例的相位分配顺序都不是 LED 编号顺序，而是作者手写的物理串联走向（蛇形）。跳过这步的典型症状是"某段不动、某段乱跳"。本板 `cirno`：6 颗，物理顺序 `LED6→LED7→LED8→LED5→LED4→LED3`，逻辑索引相对物理索引**旋转 3 位**（见 AGENTS.md）。
2. **选样式族 + 定相位步长。** 用下面的决策表。步长 × 灯数落在 **240~360** 之间最好看。
3. **定编排结构。** 三选一：单样式相位扇 / 身体分区分工 / 事件驱动三段式。见 `references/orchestration.md`。
4. **挂交互。** 触摸只开关 flag，**不改样式**——颜色混合交给全局 morph 层。
5. **按帧节拍对齐。** 官方是 **50Hz**，而且是靠 `loop()` 自己等（`while (millis() < past_t + 20)` / `delay(15)`）——
   **11 个示例没有一个真的启用 TIMER4**（全部 `begin()` = 定时器关闭）。库注释警告 `IRsend` / BME 与 TIMER4 同用会失效，
   本板同理走协作式主循环手动调用（SysTick + `STRE`）。本板是 **100Hz**（`CIRNO_FRAME_MS = 10`），**官方所有帧数常量 ×2**。
6. **验证观感。** 读 `references/cirno-porting.md` 的"自检清单"。

## 样式族决策表

| 想要的效果 | 用哪个 | 相位步长 | 备注 |
|---|---|---|---|
| 待机心跳 / 状态灯 | `breath` / `moonbreath` / `cyanbreath` | 无 | 背灯专用，三角波直写 |
| 完整彩虹流动 | `rainbow(A)` | 60°×i | 最通用，n 颗灯正好一圈 |
| 彩虹但要像素/数字感 | `rainbow(B)` | 30~60°×i | 色相量化到 32° 一档 |
| 冷/静/幽蓝氛围 | `icy(A/B)` | 通常不传（全同色） | 低亮度基底 + 稀疏高光 + 5% 异色点缀 |
| 红→橙→黄→绿秋色三角波 | `autumn` | 20°（柔）或 200°（跳） | 靠步长做子模式；**源码分支写反，实际是 0~120°**（见 `style-catalog.md` §D） |
| 高亮全彩 / 战斗 / 专注 | `gaming` | 20°×i | 比 rainbow 快约 7 倍（6.0s vs 0.85s 一圈）、亮一档 |
| 沿身体跑的一道亮带 | `sword` | 28°×i | 颜色模式与扫法解耦 |
| 稀疏星点 / 找人的信号 | `twinklestar(A)` | 无（随机） | **常态全灭**，只随机命中才亮 |
| 流星 / 沿链条依次爆闪 | `marisa_twinkle(position)` | 0005 `2,4,6,9,13,16,19,24,29` / 0006 `0,3,6,7,9,12,16,18,21,23,25,27,29` | 按时间轴爆闪，0~29 只要 0.6s |
| 技能蓄力 → 释放 | `masterspark` + `masterspark_charge()` | 0~10 | **三段式**：0.6s 蓄力 → 20 帧脉冲 → `hakkero` 单灯超亮。**只有 0005 case0 与 0006 case0/case1 有**；`hakkero=true` 只有 0006 真传了 |
| 电平表 / 进度 / 吞吐指示 | `lvmeter` + `lvmeter_input(v)` | 固定阈值表 | 位置越高越红；故意喂超量程做削顶指示 |
| 灭 | `mute` | — | H=S=V=0 |

## 全局层（样式之外的四个维度）

1. **情绪 morph**：`angry`→品红 / `cold`→蓝(190) / `heat`→红(0) / `drunk`→品红(-7)。
   `update()` 里统一混合，**任何样式都躲不掉**。「摸胸就整条变红」不需要改任何样式代码。
   新增交互优先找这一层。
2. **亮度四档**：`brightness` 0~3 循环。每个样式有**自己的表**，所以低档下某些样式几乎不可见是被接受的
   （`twinklestar` 常态全 0、`icy` 只有 3/10/20/30）。
3. **触摸上升沿 flag**：`flag==0` 才执行 + 置 1，松开清 0 → 保证"按住只触发一次"。
4. **确认反馈**：`acknowledge()` = 亮背灯 → 全灭 60ms → 灭背灯。

## 参考文件

按需读，不要一次性全读：

| 文件 | 什么时候读 |
|---|---|
| `references/style-catalog.md` | 要写某个具体样式的公式，或需要精确数值表 |
| `references/orchestration.md` | 要设计整帧的编排结构、查 7 块板的对照、换算帧数到秒 |
| `references/cirno-porting.md` | 实际动手改 `led_animation.c`；含本板缺口清单、坑、自检清单 |

原始参考（本地，可能未 clone）：`docs/ref/MoePCB/` —— 本文档全部数值、行号与坑位都对着
**revision `a6a9e36`（2023-10-17，上游 main）** 核对过（`git -C docs/ref/MoePCB log -1`）。
`docs/ref/` 被 `.gitignore` 排除，所以改完样式跑一次 `make -C firmware check-moepcb-ref`：
它逐条复核这里引用的常量与行号，clone 缺失时跳过，revision 变了会**直接报错**要求重新核对。

## 移植到本板时的硬约束

- `cirno` 单路 WS2812 输出 = **PA2**（网表标 PA13/U2.48，与实物不符，以实测为准）。
- 发送函数是裸机 RISC-V 汇编时序：**不要在发送函数内读写 `mstatus` CSR**，否则第一个数据位前就卡死。
  只在"算颜色"阶段做别的事。
- 亮度表保持 4 档整数表，**不要引入浮点插值**（QingKe V4 无 FPU）。
- 非阻塞计时必须置 `STK_CTLR` 的 `STRE`（bit3），否则 `CNTIF` 只置位一次会永久停在第一帧。
- `references/cirno-porting.md` 的「官方示例本身的 bug」是**必读**：官方有多处"作者想写的"和
  "类型/写法实际允许的"不一致（写反的分支、`uint8` 截断、宏名撞车、定义了却不调用的任务函数），
  **照抄注释而不是照抄代码就会踩进去**；还原的是官方**实际行为**。
