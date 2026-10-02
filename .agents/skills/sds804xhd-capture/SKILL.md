---
name: sds804xhd-capture
description: Capture complete one-shot bursts on a SIGLENT SDS804X HD / SDS824X HD oscilloscope over the siglent-sds MCP server, without losing the frame or truncating the record. Use when recording SWD/serial/UART/one-time-init waveforms, when a capture comes back flat or empty, when the recorded window is shorter than the event, or when asked to "capture the waveform", "save the scope recording", "record the burst", "抓波形", "保存波形", or to compute which timebase and trigger delay will cover a known-duration event. Covers length estimation, timebase selection, left-aligning the trigger, the AUTO/RUN frame-destroying trap, the MCP 5M-of-50Mpts export limit, and the screenshot-first ordering rule.
---

# SDS804X HD 一次性突发波形捕获

SIGLENT SDS804X HD / SDS824X HD，经 `siglent-sds` MCP（LAN TCP 5025 裸 SCPI）驱动。
本文只讲**怎么把一次性的完整突发抓下来并保住它** —— 通道验证、电压标定、
读数规矩见 `AGENTS.md` 的「示波器 / 仪器使用」一节。

> **机型确认**：本机实测机型是 **SDS824X HD**，不是 804X HD。
> 技能名保留 804X 是因为它是这一系列的名字，功能一致。

## 核心模型

**这台示波器是「触发点为锚、只保留窗口内内容」的存储式示波器。**
它不会"在事件发生时自动录下全部"，而是**你必须先把窗口调得够大，
再把触发点摆到窗口左侧，事件开始的那一头才不会被切掉。**

三件事决定一次捕获的成败，缺一不可：

| 要素 | 决定什么 | 搞错的后果 |
|---|---|---|
| 窗口长度（时基 × 格数） | 能不能装下整个事件 | 尾部被切掉，测到的脉冲数偏少 |
| 触发延迟（水平位置） | 事件起点落在窗口哪里 | 起点被切掉，或左边浪费一大段 |
| 触发模式 | 抓完能不能停住 | `AUTO`/`RUN` 会把已抓的帧清掉 |

**一句话：先算出事件有多长 → 选能装下它的时基 → 把触发点推到窗口最左。**

---

## 第一步：先算事件长度，别急着开抓

**不知道事件有多长，就无法判断时基选得对不对。** 本项目踩过这个坑：
以为 10 ms/div 够用，实际事件是 65 ms，尾部被切掉，
面板测出的"正脉冲数 8632"其实是被切过之后的数。

### 从协议参数算

对 SWD（本项目主要场景）：

```
线复位      = DAP_SWJ_Sequence 的时钟数，代码里 64
一次传输    = 请求 8 + 周转 1 + 应答 3 + 数据 33 + 退避 34  ≈ 110
一轮        ≈ 174 个时钟
```

```
单次事务时长 = 174 / f_SWCLK
```

- 100 kHz → **1.74 ms**
- 1 MHz   → 0.174 ms

**但主机发的不止一轮。** `pyocd connect` 或 `openocd -c "init"` 会跑
一整套初始化（读 IDCODE、配时钟、逐个核外设），量级是**几十毫秒到几百毫秒**。
实测 OpenOCD `init` + `mrw` = **约 65 ms 连续时钟**。

### 从上一次测量反推

面板测量区的「正脉冲数 N」和「频率 f」直接给出事件长度：

```
事件长度 ≈ N / f
```

实测 `8632 / 164.52 kHz = 52.5 ms`，与屏幕目视的 65 ms 同量级（差值是
尾部空闲段被算进去了）。**这个式子也用来验证抓全了没有：
如果重新抓一次 N 变小了，说明上次被切了。**

### 留余量

算出来的长度**乘 1.5~2 倍**做窗口。突发前后常有建段（枚举、复位等待），
比一次事务本身长得多。

---

## 第二步：按时长选时基

窗口 = 时基 × 水平格数（SDS804X HD 屏上 **10 格**）。

```
所需时基 ≤ 事件长度 / 10
```

再往下取一档时基（选更大的秒数/格）。

| 事件长度 | 时基 | 窗口 |
|---|---|---|
| 0.174 ms（100 kHz 单次 SWD 事务） | **20 µs/div** | 200 µs |
| 1.74 ms（1 MHz 单次事务） | **200 µs/div** | 2 ms |
| 52~65 ms（OpenOCD `init`） | **10 ms/div** | 100 ms |

**采样率随窗口反向变化**：50 Mpts 记录下，10 ms/div 时 500 MSa/s，
20 µs/div 时会被降到远低于此。**窗口越小采样率越高**，
所以不要为了"保险"一味放大时基 —— 既降采样率，又容易把细节糊掉。

**位级判读（看清每一个 bit）和"有没有活动"是两个不同的需求，必须分两次抓。**
10 ms/div 只能回答"有没有活动、频率量级、占空比"；
要看请求字节、ACK、周转窗口，得单独抓一次 20~200 µs/div。

---

## 第三步：把触发点推到窗口最左（水平延迟）

**这是本文最关键的一步，也是最容易漏的一步。**

时基决定窗口多长；**水平延迟决定触发点停在窗口的哪个位置**。
默认往往在窗口中间，于是事件的后半段挤不进右边的余量，**尾部被切**。

**做法：在时基菜单里把延迟往左调到底**，让触发标记（屏幕顶部的三角）
落在窗口**最左边**，触发点右边留出全部 10 格给事件。

面板读数上体现为两个数：

```
时基栏   「<水平偏移>  <时基>/div」     例：40.0ms  10.0ms/div
采样栏   「<Mpts>  <采样率>」            例：50.0Mpts  500MSa/s
```

**判据：水平偏移应该约等于 0，或是很小的正数。**
本项目抓取前是 `35.8ms`，触发点在窗口 40% 处 —— 右边只剩 60% 空间，
65 ms 的事件**必然被切**。**改成偏移约 0 之后，右边留足 100 ms，一次装下。**

### 怎么读回这个偏移

`get_acquisition_status_tcp` 的 `trigger_delay` 就是它（负值，秒）：

```javascript
await tools["siglent-sds"].get_acquisition_status_tcp({})
// trigger_delay: "-3.58E-02"  ->  偏移 35.8 ms
```

`-3.58E-02` 表示触发点在窗口起点右侧 35.8 ms 处。
**要它接近 0 或略为正数。**

---

## 第四步：置 SINGLE 武装，等事件

```javascript
await tools["siglent-sds"].configure_acquisition_tcp({ trigger_mode: "SINGLE" });
```

`trigger_mode` 的合法值是 **`"AUTO" | "NORM" | "SINGLE" | "STOP"`**（全大写，
传 `"SINGle"` 会被拒）。置完立刻回读确认：

```javascript
const a = await tools["siglent-sds"].get_acquisition_status_tcp({});
// a.trigger_mode === "SINGle"（面板回读是这个大小写）
// a.acquisition_status === "Ready"  -> 已武装，等触发
```

### 触发源和电平：已验证能用的别动

本项目的 SWD 台面用 **C1 上升沿 + 0.00 V**：

```text
触发 EDGE / SR / C1 / HT / OFF      (C1 上升沿)   电平 0.00 V
```

原理：SWCLK 空闲在 3.17 V，**不穿过 0 V，所以平时不触发**；
突发开始时 SWCLK 先下探到 0 V 再上升，**正好穿过 0 V 形成上升沿**，
于是触发落在第一个 SWCLK 上升沿 —— 也就是活动的真正起点。

换成 1.65 V 也能触发，但**已验证能用的不要改**。
触发源/电平要改时，改完必须重新验证它确实在活动起点触发。

---

## 第五步：抓取顺序 —— 先截图，再拉 CSV

**这一步的顺序错了，两边都拿错。** 本项目 2026-10-02 就是这么丢了一整帧。

```javascript
// 1. 确认武装
// 2. 跑事件（openocd / pyocd / 固件自检）
// 3. 【先】截图  —— 唯一全保真的记录
const shot = await tools["siglent-sds"].screenshot_tcp({ path: `${dir}/screen.png` });
// 4. 【后】拉 CSV —— 只当辅助
const w = await tools["siglent-sds"].get_waveform_tcp({
  channel: "C1", csv_path: `${dir}/C1.csv`,
  capture_mode: "immediate", restore_trmd: false });
```

**为什么截图优先**：`get_waveform_tcp` 会改变采集状态，而截图不会。
先截图就一定拿到事件当时那一帧；反过来可能拉完 CSV 才发现拉的是空闲基线，
而且那一帧已经被覆盖，谁也救不回来。

---

## 三个会毁掉记录的陷阱

### 1. `AUTO` / `RUN` 会清掉已抓到的帧

```javascript
// 绝对不要这样
await tools["siglent-sds"].configure_acquisition_tcp({ command: "auto" });
```

**一切到 `AUTO` 或发 `RUN`，示波器立刻重新采集，刚抓到的那一帧就没了。**
本项目 2026-10-02 用这个"恢复"状态，把 11:48:25 那一帧 65 ms 的完整记录覆盖掉了。

> **`command: "auto"` 和 `command: "run"` 都不是安全的查询手段。**
> `command: "run"` 只发 `ARM`，**连模式都不改**，之前一直用它结果模式其实还是 SINGLE。
> 要设模式用 `trigger_mode:`，要查状态用 `get_acquisition_status_tcp`。
> **恢复待触发状态用 `trigger_mode: "SINGLE"`，不要用 `AUTO`。**

同理，**`STOP` 之后不要发 `WFSU`** —— 会刷掉刚停下那一帧，一次性突发直接丢失。

### 2. MCP 的 CSV 导出只有记录的五分之一

面板实测 **50.0 Mpts @ 500 MSa/s = 100 ms** 记录，
但 `get_waveform_tcp` 报的 `total` 恒为 **5,000,000** —— 只有 5 M。

```javascript
// 报 5000000，实际只导出了记录的前 1/10
{ total: 5000000, returned: 5000, decimation: "minmax_envelope" }
```

**后果：CSV 装不下完整波形，窗口会自动变短。**
两次调用同一份内存深度给出过 9.996 ms 和 49.98 ms 两个不同窗口，
因为窗口是工具自己算的、且受截断影响。

**要保存完整波形，只有截图是全保真的。**
CSV 只能用来做"某段时间内有没有活动"这类粗判。

### 3. CSV 是 min/max 包络，不是等间隔采样

`decimation: "minmax_envelope"` 意味着**每一对相邻值是同一个桶的 min 和 max**。

```javascript
// 空闲的 C1，"低于阈值"恰好 50.10% —— 那是包络交替本身，不是方波
```

**不能用"低于阈值 50%"判方波。** 判读要靠边沿位置和脉宽，不要靠占比。

---

## 抓完怎么验：抓全了没有

| 检查 | 判据 |
|---|---|
| 窗口够长 | CSV 首尾时间戳量出的窗口 ≈ 时基 × 10（本项目 10 ms/div → 应为 100 ms） |
| 触发位置对 | `trigger_delay` 接近 0，不是 -3.5E-02 那种 |
| 事件没被切 | 重新抓一次，「正脉冲数」两次**相同**；变小就是上次被切了 |
| 前后有余量 | 事件起点不在窗口左边缘、终点不在窗口右边缘 |
| 帧还在 | `acquisition_status` 仍是 `Stop`（不是 `Ready`），`trigger_mode` 仍是 `SINGle` |

**「正脉冲数」这个数是最好用的自检** —— 它直接反映窗口装下了多少个周期。

---

## 抓不到 / 抓成平的两条常见原因

| 现象 | 原因 | 怎么办 |
|---|---|---|
| 拉回来两路都是直流 | **触发还没发生就拉了** | 确认 `acquisition_status` 从 `Ready` 变成 `Stop` 再拉 |
| 拉回来 0 点（只有表头） | 空帧，或该通道没在这帧的记录里 | 核对点数与同设置下已知正常的值；**0 点 ≠ 没有波形** |
| 事件明明发生了但抓不到 | 触发条件不成立（如电平设在 0 V 而信号空闲在 3.17 V，且从不穿过 0 V） | 对着实际信号电平重设触发电平，再验证它在活动起点触发 |

**判"这帧到底有没有东西"不能只看 CSV 有没有点、格式对不对、数值合不合理。**
要核对：点数是否与同设置下已知正常时一致 + 里面有没有你预期的事件。
**一次抓取可以完全正常却什么都没抓到，而且不会报任何错。**

---

## 面板读数的坑

- **`峰峰值` 和 `顶峰值 − 底峰值` 经常对不上。** 实测 `峰峰值 4.50000 V`
  而 `3.18333 − 0.008333 = 3.175 V`，`均方根 2.5605 V` 也与 0↔3.17 V 方波的
  理论值 2.24 V 不符。测量项与峰值项大概率不是同一个通道/探头倍率口径
  （面板当时选中 C4，2.00 V/div、offset −2.40 V）。
  **只用它们判断"有没有活动、频率量级、占空比、边沿快慢"，绝对电压要重新标定。**
- **`f < 2.0Hz` / 测量项全 `***` 表示当前没有有效记录**（武装待触发时的正常状态）。
- **测量项属于当前选中的通道**（面板右上角显示），不是"所有通道的"。
  换通道要重新读。

---

## 存档该留什么

一次捕获至少留：

1. **截图 PNG** —— 权威记录，含波形 + 全部测量读数 + 触发时间戳
2. **完整设置** —— 时基、水平偏移、Mpts、采样率、四路 V/div/offset/耦合/探头倍率、
   触发源/电平/沿、触发模式
3. **触发时刻** —— 用来和主机侧日志对时
4. **CSV** —— 明确标注它只覆盖记录的一部分
5. **操作原文** —— 跑的是哪条 openocd / pyocd 命令
6. **一句话结论** —— 抓到了什么、没抓到什么、有什么读数自相矛盾

参考实例：`artifacts/scope_2026-10-02_openocd_mrw_5C001000/README.md`
（含一次成功、一次丢失、以及被推翻的错误结论的全过程）。
