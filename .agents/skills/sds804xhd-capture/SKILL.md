---
name: sds804xhd-capture
description: Configure a SIGLENT SDS804X HD / SDS824X HD oscilloscope to capture a complete one-shot or repetitive burst, and save the capture without losing the frame. Use when recording SWD, serial, UART, power-up init, or any one-time transient; when a capture comes back flat, empty, or half-truncated; when asked to "capture the waveform", "save the scope recording", "record the burst", "抓波形", "保存波形", or to work out which timebase, trigger level, and horizontal delay will cover an event of a given length. Covers the mandatory set-timebase-then-set-delay ordering, single-shot arming, the AUTO/RUN frame-destroying trap, the MCP 5M-of-50Mpts export limit, min/max envelope decimation, and the screenshot-first ordering rule.
---

# SDS804X HD 突发波形捕获

SIGLENT SDS804X HD / SDS824X HD，经 `siglent-sds` MCP（LAN TCP 5025 裸 SCPI）驱动。
本文只讲**怎么把一段突发完整调进窗口、并把这一帧保住**。

电压标定、通道验证、读数可信度的判据在 `AGENTS.md` 的「示波器 / 仪器使用」一节。

> **机型**：本机实测是 **SDS824X HD**。技能名沿用系列名，功能一致。

---

## 核心模型

**这是触发点为锚、只保留窗口内内容的存储式示波器。**
它不会「事件发生就自动录下全部」—— 你必须先把窗口调够大、
再把触发点摆到窗口左侧，事件的头尾才都落在窗内。

**四步有严格顺序，一步都不能省：**

| 步骤 | 做什么 | 跳过会怎样 |
|---|---|---|
| 1 | 按时基设窗口 | 事件被切 |
| 2 | **设水平延迟到窗口左侧** | 触发点不在活动起点，抓到的不是那一段 |
| 3 | 启用单次武装 | 抓不住，或抓到旧的 |
| 4 | 触发信号源 | —— |

**顺序是硬性的：改一次时基就必须重设一次延迟。**
先设延迟再改时基，延迟会随窗口变化被重置 —— 白设。

---

## 第 1 步：按时基设窗口

窗口 = 时基 × 水平格数（SDS804X HD 屏上 **10 格**）。

```
所需时基 ≤ 事件长度 / 10
```

估事件长度：`(固定开销 + 传输开销 + 往返间隙) / f_clock`，
或用上次测量的 `正脉冲数 / 频率` 反推，**再乘 1.5~2 倍留余量**。

**采样率随窗口反向变化。** 不要为「保险」一味放大时基 ——
既降采样率，又把细节糊掉。**要装全就调延迟，不要靠放大时基解决。**

**1-2-5 档位序列**：`8.00E-4`、`3.00E-4` 不是合法档，会被面板归到邻近档
（`8.00E-4` → `1.00E-3`）。**必须回读确认实际生效值。**

---

## 第 2 步：设水平延迟到窗口左侧 ← **最关键，也最常被跳过**

**这是「明明有信号却抓不到」的头号原因。**

时基决定窗口多长；**水平延迟决定触发点停在窗口哪里**。
默认常在窗口中间，于是事件后段挤不进右边余量，**头尾被切**。

**做法：把延迟往左调到底，让触发标记（屏幕顶部三角）落在窗口最左端，
触发点右边留出全部 10 格。**

### 延迟值 = 时基 × 4（向左为负）

**屏上 10 格、中心为 0，触发点在最左端就是 −4 格。**
所以**延迟秒数 = 时基秒数 × 4，取负**：

| 时基 | 格 | 窗口 | 延迟设成 |
|---|---|---|---|
| 20 µs/div | 2.00E-5 | 200 µs | `-8.00E-5` |
| 200 µs/div | 2.00E-4 | 2 ms | `-8.00E-4` |
| 1 ms/div | 1.00E-3 | 10 ms | `-4.00E-3` |
| 10 ms/div | 1.00E-2 | 100 ms | `-4.00E-2` |

**可用的 SCPI 顺序**（面板若支持直接选「左侧」，用面板更省事）：

```javascript
// 延迟 -> 水平位置，量纲是秒
await tools["siglent-sds"].configure_acquisition_tcp({ trigger_delay: "-4.00E-3" });
// 等价 SCPI: :TRIG:HDELE -4.00E-3   或   :HTRIG:HPOS ...
```

### 判据与回读

```javascript
await tools["siglent-sds"].get_acquisition_status_tcp({})
// trigger_delay: "-4.00E-03"  ->  在最左端
// trigger_delay: "-1.40E-03"  ->  只在窗口 35% 处，右边余量不够
```

**`trigger_delay` 只能设成档位值，不是任意数。**
从当前值逐档往左试，每档回读一次。
**每次改完时基，立刻重新设延迟 —— 这是硬性要求，不是可选项。**

### 偏移与窗口不符就是没装全

若 `|trigger_delay| < 时基 × 4`，说明触发点没到左端，右边余量不足，
**事件尾部会被切**。**别等到抓完才发现，切掉的波形救不回来。**

---

## 第 3 步：启用单次武装

**必须在设好时基和延迟之后才启用。** 顺序反了会被前面的设置重置。

```javascript
await tools["siglent-sds"].configure_acquisition_tcp({ trigger_mode: "SINGLE" });
const a = await tools["siglent-sds"].get_acquisition_status_tcp({});
// a.trigger_mode       === "SINGle"    （面板回读是这个大小写）
// a.acquisition_status === "Ready"/"Arm"  -> 已武装，等触发
```

`trigger_mode` 合法值是 **`"AUTO" | "NORM" | "SINGLE" | "STOP"`（全大写）**，
传 `"SINGle"` 会被拒。

**上一帧已是 `Stop` 时必须重新武装** —— 抓完一帧就停，
不重置就永远停在旧帧上，看起来像「触发条件不成立」。

**触发源和电平要对准实际信号。** 把电平设在信号从不到达的值，
触发条件永远不成立：

| 信号特征 | 触发设置 |
|---|---|
| 空闲高、突发时拉低再拉高 | 上升沿 + 电平设在**空闲与低电平之间** |
| 空闲低、突发时拉高 | 上升沿 + 电平设在**低与高电平之间** |
| 周期性方波 | 上升沿 + 约 50% 电平 |
| 窄脉冲 | `WINDOW` 触发，或提高电平避开噪声 |

**已验证能用的组合不要随手改。** 要改时改完必须验证它落在事件起点。

---

## 第 4 步：触发信号源，然后抓

信号源开始动作后，`acquisition_status` 变成 `Stop`，那一帧就固定住了。

**抓取顺序 —— 先截图，后导数据：**

```javascript
// 1. 确认已 Stop
// 2. 【先】截图 —— 唯一全保真的记录
const shot = await tools["siglent-sds"].screenshot_tcp({ path: `${dir}/screen.png` });
// 3. 【后】导 CSV —— 只当辅助
const w = await tools["siglent-sds"].get_waveform_tcp({
  channel: "C1", csv_path: `${dir}/C1.csv`,
  capture_mode: "immediate", restore_trmd: false });
```

**为什么截图优先**：导数据会改变采集状态，截图不会。
先截图就一定拿到事件当时那一帧；反过来可能导完才发现拿到的是
触发前的基线，而且好帧已被覆盖，谁也救不回来。

---

## 完整流程模板

```javascript
const TB = "1.00E-3";          // 时基，按事件长度选
const DELAY = "-4.00E-3";      // 时基 × 4，向左
const dir = "/path/to/capture";

await tools["siglent-sds"].configure_acquisition_tcp({ timebase: TB });          // 1
await tools["siglent-sds"].configure_acquisition_tcp({ trigger_delay: DELAY }); // 2
await tools["siglent-sds"].configure_acquisition_tcp({ trigger_mode: "SINGLE" }); // 3
const a = await tools["siglent-sds"].get_acquisition_status_tcp({});
// 回读确认：timebase / trigger_delay / trigger_mode 三项都对
// 然后触发信号源，等 status 变 Stop
// 4
```

**三次设置 + 一次回读，一个都不能省。**

---

## 会毁掉记录的三个陷阱

### 1. `AUTO` / `RUN` 会清掉已抓到的帧

```javascript
// 不要这样
await tools["siglent-sds"].configure_acquisition_tcp({ command: "auto" });
```

**一切到 `AUTO` 或发 `RUN`，示波器立刻重新采集，刚抓到的那一帧就没了。**

> `command: "auto"` 和 `command: "run"` **都不是安全的查询或恢复手段**：
> `command: "run"` 只发 `ARM`，**连模式都不改**。
> 要设模式用 `trigger_mode:`，要查状态用 `get_acquisition_status_tcp`。
> **恢复待触发状态用 `trigger_mode: "SINGLE"`，不要用 `AUTO`。**

同理，**`STOP` 之后不要发 `WFSU`** —— 会刷掉刚停下那一帧。

### 2. MCP 的 CSV 导出只有记录的一部分

面板实测 **50.0 Mpts @ 500 MSa/s = 100 ms**，
但 `get_waveform_tcp` 报的 `total` 恒为 **5,000,000** —— 只有 1/10。

**后果：窗口自动变短，尾部被切。** 同一份内存深度两次调用还可能给出
不同窗口（9.996 ms 和 49.98 ms），因为窗口是工具自己算的。

**要保存完整波形，只有截图是全保真的。**
CSV 只能做「某段时间内有没有活动」这类粗判。
**窗口长度自己从 CSV 首尾时间戳量，不要信工具报的值。**

### 3. CSV 是 min/max 包络，不是等间隔采样

`decimation: "minmax_envelope"` 意味着**每一对相邻值是同一桶的 min 和 max**。

**不能用「低于阈值 50%」判方波** —— 完全平直的通道也会给出恰好 50%。
判读要靠边沿位置和脉宽，不要靠占比。

---

## 自检：抓全了没有

| 检查 | 判据 |
|---|---|
| **延迟到位** | **`|trigger_delay|` ≈ 时基 × 4** |
| 窗口够长 | CSV 首尾时间戳量出的窗口 ≈ 时基 × 10 |
| 结构完整 | 截图能看到「活动 → 空档 → 活动」重复结构，或事件首尾都有余量 |
| 脉冲数稳定 | **重抓一次，「正脉冲数」两次相同**；变小就是上次被切了 |
| 帧还在 | `acquisition_status` 仍是 `Stop`，`trigger_mode` 仍是 `SINGle` |

**「正脉冲数」是最有效的自检** —— 它直接反映窗口装下了多少个周期，
而频率、占空比即使被切了也仍然看起来正常。

### 拿不准就时基 ×4 复核

**把时基放大 4 倍、延迟重设为新的「时基 × 4」、重抓一次。**
活动占窗口比例从「顶到边」变成「只占中间一段」，就说明原来被切了。

### 「信号真的不动」还是「没抓到那一段」

| | 真的不动 | 没抓到 |
|---|---|---|
| 活动占窗口比例 | 只占中间一小段，两侧大片空白 | **顶到窗口两端**，或只有半截 |
| 截图结构 | 一次孤立的平段 | **看不到重复的「活动→空档→活动」** |
| 时基 ×4 后 | 比例不变 | **比例明显变小，能看见完整的活动块** |

**没做过这个复核之前，不要写下「这条线不动」这种结论。**

---

## 抓不到 / 抓成平的常见原因

| 现象 | 原因 | 怎么办 |
|---|---|---|
| 两路都是直流 | **触发还没发生就导了数据** | 确认 `acquisition_status` 从 `Ready`/`Arm` 变成 `Stop` |
| 返回 0 点（只有表头） | 空帧，或该通道没在这帧的记录里 | 核对点数；**0 点 ≠ 没有波形** |
| 事件发生了但抓不到 | **触发条件不成立**（电平设在信号从不到达的值） | 对着实际信号电平重设 |
| 抓到的是接插瞬间的一根跳变 | **触发点不在活动起点，或时基/延迟没设对** | 按上面四步重做，延迟 = 时基 × 4 |
| 停在旧帧上不再更新 | **上一帧已 `Stop`，没重新武装** | 重发 `trigger_mode: "SINGLE"` |
| 活动顶到窗口两端 | 时基太小，或延迟没推到左侧 | 见第 2 步 |
| 活动只有一半 | 装下一轮中段，没装下整数轮 | 放大时基 + 延迟推左 |

**判「这帧到底有没有东西」不能只看 CSV 有没有点、格式对不对、数值合不合理。**
**一次抓取可以完全正常却什么都没抓到，而且不会报任何错。**

---

## 先建基线，再测差异

**做对照实验前，先固定「条件 A」那一侧的读数。**

同一个测量在两种条件下给出完全相同的数字时，这个数字**不携带任何信息**。
**只有出现差异，结论才成立。**

一份合格的基线要同时满足：

| 项 | 判据 |
|---|---|
| 链路层正常 | 通信/协议层能正常应答，不是哑的 |
| 信号线上有活动 | 时钟/载波频率与请求值吻合 |
| 窗口装得下 | 截图能看到完整的重复结构或完整单次事件 |
| 测量值集中 | 重复测量全部落在同一个值上，不是散开的噪声 |
| 静止通道表现合理 | 摆幅符合该通道空闲时的预期特征 |

**「测量值集中」是基线有效的关键。** 散开说明后面所有基于单次读数的
结论都不成立 —— 先把台面和配置弄对，再谈读数。

有了基线，条件 B 下只要出现任一变化，就能干净归因：

- 关键读数从 A 值变成另一个**稳定**值
- 某个通道出现 A 条件下没有的电平/波形特征

两者都不出现时，A 值不能当结论用。

**再加一条「拆线对照」**：测完把线从被测件上拔掉，用完全相同的命令再测一次。
读数若完全一样，说明这次测量没有分辨力，先查接线再解读数据。

---

## 面板读数的坑

- **`峰峰值` 和 `顶峰值 − 底峰值` 经常对不上。** 实测 `峰峰值 4.50000 V`
  而 `3.18333 − 0.008333 = 3.175 V`，`均方根 2.5605 V` 也与 0↔3.17 V
  方波的理论值 2.24 V 不符。测量项与峰值项大概率不是同一通道或同一
  探头倍率口径。**只用它们判断「有没有活动、频率量级、占空比、边沿快慢」，
  绝对电压一律按 `AGENTS.md` 的规矩重新标定。**
- **`f < 2.0Hz` / 测量项全 `***` 表示当前没有有效记录**（武装待触发时的正常状态）。
- **测量项属于当前选中的通道**（面板右上角显示），换通道要重读。
- **探头倍率要核对。** 面板按探头倍率换算过，读数口径可能与探针尖端电压不同。

---

## 存档该留什么

1. **截图 PNG** —— 权威记录，含波形 + 全部测量读数 + 触发时刻
2. **完整设置** —— 时基、水平延迟、Mpts、采样率、各通道 V/div/offset/耦合/探头倍率、
   触发源/电平/沿/模式
3. **触发时刻** —— 用来和触发源侧日志对时
4. **CSV** —— 明确标注它只覆盖记录的一部分
5. **触发源的操作原文** —— 跑的是哪条命令
6. **一句话结论** —— 抓到了什么、没抓到什么、有什么读数自相矛盾
