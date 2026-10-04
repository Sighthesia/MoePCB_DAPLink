# ReimuMoePCB DAPLink

CH32V208WBU6 PCB 调试器固件，目标是通过 USB HID 提供 ARM CMSIS-DAP/SWD 探针；`firmware/` 是可执行代码入口，PCB 网表和图案转换脚本位于仓库根目录。`reimu` 与 `cirno` 分支对应不同的 WS2812 硬件变体。

---

# 现状总览（2026-10-04，最后更新）

> **先读这一节，再往下翻。**下面的历史小节按时间顺序保留，
> 大量结论已被后续测量推翻，**带删除线的或标「已作废」的都不要再引用**。

## ⚠️ 2026-10-04 当日推翻并重写：pyocd 现在也不通了

**上面那一节写的「pyocd 走通、烧录校验通过」是历史状态，不是现在。**
现在 **pyocd 在本探针上也读不出目标**。这一节是本文件当前唯一的真相。

### 判决基准第一次真正成立（这是本项目最缺的东西）

同一套SWD 线、同一颗 H750、同一份供电，先后接两块探针：

| 探针 | 结果 |
|---|---|
| **Horco `88cc9289`（`faed:4873`）** | **3/3 读出 `0x20036450`，`0x08000004 = 0x0800F761`** |
| **本探针 `0123456789`（`1a86:8019`）** | **3/3 `No ACK`（ACK `0b111`）** |

**目标板、接线、供电、目标固件全部排除。故障在本探针这一侧。**

这一次测量同时满足三个前提，这在之前的排查里从来没同时成立过：
① 目标活着 ② 目标刚被**另一块探针**验证过 ③ 我方仪器被固件自证过。
**以前所有「探针侧已排除」的结论都是在缺 ② 的情况下得出的，不要引用。**

### `1f95d09` 不是元凶（已实测推翻）

它的提交说明自己写着「**Not verified on hardware yet ... the bench has been drifting**」，
是照外部先例推出来的。2026-10-04 把方向管理**整段移除**、重编译、刷机、
在**已验证健康的目标**上重测 → **pyocd 依然 3/3 失败。**

**尺寸算术佐证这次实验可信**：回退版固件 **21644 字节**，
而本文档记的「已知可用固件」是 **21532 字节**，差 **112 字节**
正好是 `c1ba1f1` 加的丢包诊断代码。回退版 + 52 字节（`1f95d09`）= 21696。

**`1f95d09` 已恢复**（提交 `1676642`）——它修的缺陷是真的
（序列后必须释放 SWDIO，否则读到的 `0b111` 是探针自己驱出来的），**只是不是病因**。

### 当日排除的四条

| 假设 | 判决 | 依据 |
|---|---|---|
| 线复位后缺空闲周期 | **排除** | 追加 0/2/4/8/16/32/64 个高电平周期，**七档读数完全相同**（全 `0b111`） |
| 引脚释放缺失，探针自己驱高盖住目标 | **排除** | `SW_DP.c:225` 的 `PIN_SWDIO_OUT_DISABLE()` **无条件**，在周转和读 ACK 之前 |
| 自持续流量卡在开启、主循环被占满 | **排除** | 厂商命令 `0x0F` 回 `active=0`、次数 0 |
| 时钟 / `SWD_Configure` / 序列形状的组合 | **排除** | 5 种组合（100k/10k × 配与不配 × 56-16-56 / 16-16-16）全 `0b111` |

### ACK 形态变了：问题不再是「目标不应答」

openocd 出现过一次 **`ACK 0b000` + DPIDR 读出 `0xfffb000f`**。

| ACK | ADIv5 含义 | 说明 |
|---|---|---|
| `0b001` | OK | 正常应答 |
| `0b111` | 那头没东西 | 线上只有上拉 |
| **`0b000`** | **PROTOCOL_ERROR** | **目标在解析帧，并主动报告「解析不了」** |
| `0b101` | WAIT | 认出帧，这次访问没完成 |

`0xfffb000f` 不是全 `0xffffffff`，说明 SWDIO 上**有真实低电平**，
目标的驱动**部分**上了总线。**问题形态从「目标不应答」变成「目标应答但解析不了我们的帧」。**

⚠️ **但这个状态复现不出来**：上面那 5 种组合全部退回 `0b111`。
**不要把它当结论用。**

### `DAP_PACKET_COUNT` 理论已出局（已被代码级反证推翻）

- 改成 `4U` 并**同步**把主循环改成排空队列 → **pyocd 也一起坏了**
  （连 DPIDR 都读不到，`dap init` 报 `cannot read IDR`）。
  拆回单变量只测 `Packet Count` → 仍坏。
- 原因：`DAP_RT_SLOTS` 本来就是 4，队列够深；真正的问题是
  `dap_rt_send_pending()`（`usb_dap_native_runtime.c:184`）**每轮主循环只发 1 条响应**，
  收发速率不对称 → 主机按流水发、响应发不出去 → 超时。
  **报 4 等于虚报能力。**
- **反证（关键）**：openocd 在 `packet_count=1` 下是**严格同步**的
  （`cmsis_dap.c:914` `run_queue`：写一条、阻塞等应答、再写下一条），
  所以**我们的丢包路径根本不会被触发**。实测丢包计数 `req=0 resp=0`，证实。
- 顺带**订正一个写错的事实**：CherryDAP 的 `DAP_PACKET_COUNT` 是 **8 不是 32**
  （`grep "=32"` 零命中）；报 32 的是 Horco。而 openocd 侧
  `MIN(3, 8)` 与 `MIN(3, 32)` **行为完全一样**——这个数字差异**根本不解释任何事**。

### 当前板子上跑的是**回退版**固件

源码已恢复 `1f95d09`（提交 `1676642`）并重编译出 21696 字节，
**但板上还是回退版（无方向管理）**。下次刷机时一并刷回。

### 下一步：只有示波器有分辨力

软件侧能查的都查完了，剩下的分歧在**线上电平**层面。
**背靠背 A/B**：同一套线、同一颗目标，本探针抓一次传输 → 换 Horco 抓一次，
**同样时基、同样探点**，然后 diff 请求相位 / ACK 窗口 / 数据相位。

参考：CherryDAP 的静态比对报告在 `docs/openocd_ab_diff_report.md`
（结论：命令层与 SWD 位时序层两边功能等价，可关掉）。

## 一句话结论（2026-10-03 当日推翻并重写）

**探针能读 STM32H750，已经用它成功烧录并校验通过。**
**「SWD 读不出目标」这个结论是错的，来源是工具路径，不是硬件。**

`pyocd` 走通；本仓库的 `target_ident.py`（内部用 pyocd API）也走通。
两条都读出 **DPIDR = `0x6BA02477`**、**`DBGMCU_IDC(0x5C001000) = 0x20036450`（DEV_ID 0x450，H750）**。

**烧录命令（可直接复制）：**

```bash
pyocd load -O connect_mode=attach \
  --probe 0123456789 --target stm32h750xx --freq 100000 \
  STM32H750VBT6_NUEDC.elf
# -> identical 82944 bytes (81 pages) at 7.05 kB/s
```

**两个必须的参数，缺一个就失败：**

| 参数 | 不加会怎样 | 原因 |
|---|---|---|
| `-O connect_mode=attach` | `assert_reset_for_halt` → **AssertionError**，一个字节都写不进 | pyocd 默认 `halt` 模式会先 `safe_reset_and_halt()`，它 `assert self.dp.is_reset_asserted()`，本探针的 nRESET 通路不满足，断言直接崩 |
| `--freq 100000` | 跑几秒后 `No ACK` / `FAULT ACK`，ROM 表扫描中途崩 | 时钟上限：**10/20/50/100 kHz 可用，200 kHz 不行**。上限以下不是「读不到」，是**读到一半掉** |

**当前固件下固件实测：** pyocd `Connected to STM32H750xx [Running]`，
Cortex-M7 r1p1 识别成功（ROM 表、FPB/DWT/ITM 全部枚举出来）。
烧录后 `0x08000004 = 0x0800F761`（新向量表），`DHCSR = 0x01010001`（在跑，未 halt）。

## OpenOCD 的可用性边界（2026-10-03 实测；下面的"根因"已被推翻，见后）

**能连、能认芯片，但过不了 target examination，因此不能烧录也不能调试。**
本项目当前**只能用 pyocd**。

| 能力 | 实测 |
|---|---|
| 连接探针 | ✅ `Using CMSIS-DAPv2 interface with VID:PID=0x1a86:0x8019, serial=0123456789` |
| 读 DP IDCODE | ✅ `SWD DPIDR 0x6ba02477` |
| 识别内核 | ✅ `[stm32h7x.cpu0] Cortex-M7 r1p1 processor detected` |
| **`init` 完成 target examination** | ❌ `ap2` / `cpu0 examination failed` |
| `mrw` 读内存 | ⚠️ 成功过 1 次，之后连续 3 次全失败 |
| `halt` / `reset halt` | ❌ `Target not examined yet` / `Not halted` |
| `program ... verify` | ❌ 同上（连不进 halted 就不能烧） |

**稳定的部分只有一条**：openocd 必须在 target examination 阶段做**上百次** SWD 传输
（ROM 表全枚举），本探针在大量连续传输下过不去；pyocd 每次连接只做少量传输，能躲过去。
**「为什么连续传输会失效」至今没有定位。**

**失败点有日志判据**（`openocd -d4`，这条可复现）：

```
DP write reg 8 2000000
AP write reg 0 a2000020
AP write reg 4 0
AP read  reg 0 0      <-- 这里
SWD ack not OK @ 3 JUNK
```

openocd 的一批 5 项里前 4 项正常，**批内的 `AP read` 项 ACK 落进 JUNK**。
**与时钟无关**：100 / 50 / 20 kHz 三档全部在同一处失败，**降速无用**。

⚠️ **`JUNK` 不是编码不兼容**：openocd 的 `cmsis_dap.c:865` 是
`ack = resp[2] & 0x07`，只认 `1=OK` / `2=WAIT` / `4=FAULT`，**其余一律叫 JUNK**。
固件失败时返回 `5` 或 `7`，正落进 JUNK 那一档。
**JUNK 是「传输失败」的措辞，读到它只说明那一次传输失败了。**

⚠️ **`mrw` 那次成功不可复现**（同一命令连跑 3 次全败）。
按第 13 条规矩的反面：**一次成功不能当成能力**，要么稳定复现，要么当作没有。

### ~~已作废的根因：SWJ_Sequence 线复位 + 8 低脉冲~~（2026-10-03 当日推翻）

曾断言「`DAP_SWJ_Sequence` 的线复位序列把 SWD 打进失效状态，`12 08 00`（8 个低脉冲）
是解药，openocd 缺这一条所以失败」。**这个结论是错的，两处都错：**

1. **干净重测（`clean_ab.py`，每轮复位目标、中途不读、每条用例跑两遍）**
   显示**任何一条 `DAP_SWJ_Sequence` 之后都失效**——单独的 `12 08 00`（8 低）也失效：

   ```
   不发序列（基线）   OK     OK
   51 高             0b111  0b111
   16 位 9e e7       0b111  0b111
   8 低              0b111  0b111     <-- 「解药」自己也失效
   8 高              0b111  0b111
   openocd 全套      0b111  0b111
   全套 + 8 低       0b111  0b111     <-- 「全套+解药」也失效
   ```
   **两列都可复现**，所以这不是噪声。**「8 低能恢复」是坏状态上的假象。**

2. **当时那张二分表（k=8,9,10 坏、k=11 好）是在坏状态上取的数**，
   生成它的脚本每轮读两次，那两次读本身就把状态推进了。

**教训：那张二分表长得很有说服力（转折点干净、两端可复现），
但它建立在一个会自我污染的测量过程上。**

### 本轮翻车的两个测量错误（第 22 条，见方法教训）

1. **一次失败的读会污染后续状态。** 「逐条试某个命令能不能恢复」这类实验，
   必须在每条用例结束时才读一次；中途每步都读，第一次失败读就把后面全毁了。
   `pin_state.py` / `cumulative.py` / `single_var.py` 因此全部作废，
   `replay.py` 成功只是因为它一气呵成、中途一次都不读。
2. **基准会静默失效，必须每轮核对。** openocd 跑过几次之后，
   **pyocd 也读不到了**（DPIDR 读出 `0xfffe053f` 这种垃圾值），
   之后所有实验都是在坏状态上做的。`DAP_ResetTarget`（驱动 PA3/H1.11）能恢复一次，
   但恢复后很快又坏。

**所以现在不能改固件**：改一个没验证的假设，改完也无法验证（要刷机，
而刷机前的验证台本身就不可靠）。


---

### 序列前后切换 SWDIO 方向（提交 `1f95d09`）：**修复是对的，但不是病因**

改法：`DAP_SWJ_Sequence` 前 `PIN_SWDIO_OUT_ENABLE()`、后 `PIN_SWDIO_OUT_DISABLE()`。

**刷机后用固件自证命令确认：这个修复确实生效了。**
厂商命令 `0x80 0x01`（`SWDIO_DIAG_READ`）纯读寄存器、不经 SWD 传输，
所以在 SWD 已坏的状态下照样能问固件。解码它的报告
（`DAP_vendor.c:165` 起；实测响应 15 字节，`[2]`=SWDIO CFG nibble）：

```
Connect 之后   80 01 03 03 01 00 01 ...   SWDIO nibble = 0x03  推挽输出
序列之后       80 00 08 03 01 01 01 ...   SWDIO nibble = 0x08  输入+上拉，已释放
完整线复位后   80 00 08 03 01 01 01 ...   同上
线复位 + 8 低  80 00 08 03 01 01 01 ...   同上
驱低后         80 00 03 03 00 01 00 ...   nibble=0x03，电平读回 0（判据自洽）
释放后         80 01 08 03 01 01 01 ...   nibble=0x08
```

**所以「序列把 SWDIO 留在推挽、读回自己输出」这个 bug 是真的，也修掉了。**
**但 openocd 仍然在同一个地方失败** —— 说明它**不是**病因。
**这轮的收获是把探针侧引脚配置这个变量彻底排除了。**

### 示波器实测（`siglent-sds`，10× 探头，1 kHz 时钟把 51 位序列拉长到约 51 ms）

**通道归属按跳变判据认定，不采信标注**（AGENTS.md 教训 16）：
C1 有 30% 低电平和过冲 → **C1 = H1.9 = SWCLK**；C2 平直 → **C2 = H1.7 = SWDIO**。

| 通道 | 电压范围 | 低电平占比 | 平台 |
|---|---|---|---|
| C1 (H1.9, SWCLK) | −1.167 ~ 4.233 V | **30.0%** | 高 3.267 V 中位，低 0.000 V 中位 |
| C2 (H1.7, SWDIO) | 2.800 ~ 3.667 V | **0.0%** | 全程高 |

**SWDIO 全程 100% 为高，符合序列内容（51 个全 1），看不出异常。**

**SWCLK 有明显下冲：低于 0 V 的样本占 14.7%，最深 −1.167 V** ——
超出 3.3 V 器件的绝对最小额定。过冲（>3.5 V）只有 25 个样本，可忽略。

⚠️ **但这条不能直接当成病因**：AGENTS.md 记过本探针 SWCLK 下冲 −1.10 V，
而**能读出 IDCODE 的 XRDAP 是 −1.80 V**（更大却能工作），
那条线索当年就是因此作废的。**教训 17：「拿我方比参照物差的指标当成原因」，
先确认参照物的数再谈。** 现在只是把它重新摆回台面，**没有翻案**。

### 干净基准下重新确立的事实（2026-10-03，可复现）

**关键前提**：每轮起点统一为 —— 让出 v2 接口 → `dap_probe.py --reset-target`
→ pyocd 读 `0x5C001000` 确认基准 → 重新 claim。**不这样做读数全是噪声。**

| 观测 | 结果 |
|---|---|
| **openocd 那批 5 项，单独发给固件** | **`count=5 ACK=1(OK)`，五项全部成功**（两轮可复现） |
| 紧随其后的判读包 | 也 OK |
| **无前缀 → 上面那条批** | OK |
| **任何 `DAP_SWJ_Sequence` 之后 → 同一条批** | **`0b111`**（一次 51 高就够；两轮可复现） |

**所以 openocd 发的命令本身固件执行得完全正确。
问题出在它的前置流程里有 `DAP_SWJ_Sequence`，而序列之后 SWD 就废了。**

**已排除的恢复手段（序列之后全部无效，两轮可复现）**：

`重新 Connect` / `Disconnect+Connect` / `连续 Connect 两次` /
`再补一次完整线复位` / `256 个高（更长线复位）` / `32 次单低脉冲` /
`线复位 + 32 个 8 低` / **`nRESET 脉冲`**（`DAP_SWJ_Pins` 与 `DAP_ResetTarget` 都试过，
固件里两者是同一段代码，见 `DAP_config.h:383-396`）

### 二分 pyocd 的连接序列：**20 条里没有一条是解药**（2026-10-03）

基准统一为「reset-target → pyocd 确认 → 独立进程 worker」，每条用例读一次、
读在最后、跑两遍看可复现。**结果：`k=0..20` 全部 `0b111`，包括完整序列。**

被扫的 20 条就是 pyocd 连接时实际发的（从 debug 日志逐字节抄）：
`DAP_Info ×9` / `SWJ_Clock` / `Connect` / `SWJ_Clock` / `04 02 96 00 00 00` /
`SWD_Configure` / `HostStatus ×2` / `SWJ_Seq 51高` / `SWJ_Seq 16位` /
`SWJ_Seq 51高(2)` / `SWJ_Seq 8低`

**所以「pyocd 能从坏状态恢复」这个前提本身需要重新审视**：
它可能不是某条命令的效果，而是**某个我还没复现出来的条件**。

### 判决性对照：Horco 探针（2026-10-03，另一份固件）

新插入一块 **Horco（`faed:4873`，固件报 `V208 v0.1`，唯一 ID 每次插拔都变）**，
线接在它上面跑同一套 openocd 命令。**两块板子失败的位置不同：**

| 能力 | 本探针 ReimuMoePCB | **Horco** |
|---|---|---|
| 连接 / 识别 v2 接口 | ✅ | ✅ |
| `SWD DPIDR 0x6ba02477` | ✅ | ✅ |
| `Cortex-M7 r1p1 detected` | ✅ | ✅ |
| **`init` target examination** | ❌ 失败 | ✅ **通过** |
| `mrw 0x5C001000` | ❌ `Target not examined yet` | ✅ `0x20036450` |
| `reset halt` | ❌ `Not halted` | ✅ `pc=0x0800f760 msp=0x20020000` |
| **`program ... verify`** | ❌ 进不了 halted | ❌ **`auto_probe failed`** |

**这修正了一个模糊表述**：openocd 的 SWD 通信链路**本身没问题**
（Horco 上 examination 全过），**本探针的 examination 失败确实是固件侧缺陷**。
但**两者都写不进 flash** —— 失败点从「连不进」后移到了 `auto_probe`，
也就是 flash 算法加载阶段。**这是另一个问题，机制未定位，本轮不下结论。**

### 参考实现对照：[CherryDAP](https://github.com/cherry-embedded/CherryDAP)（Apache-2.0）

CherryDAP 是基于 CherryUSB + ARMmbed DAPLink 的模板，`DAP/Source/` 下的
`DAP.c` / `SW_DP.c` 与本仓库同源。逐行比对后，**两条路径的差异正好解释了现象**：

```c
// DAP_SWD_Sequence (0x1D) —— 上游写法，本仓库完全一致（DAP.c:529-537）
if ((sequence_info & SWD_SEQUENCE_DIN) != 0U) {
  PIN_SWDIO_OUT_DISABLE();
} else {
  PIN_SWDIO_OUT_ENABLE();
}
SWD_Sequence(sequence_info, request, response);
if (sequence_count == 0U) {
  PIN_SWDIO_OUT_ENABLE();     // <-- 最后一段结束时收回推挽
}
```

**`DAP_SWD_Sequence` 每段都显式设方向、末尾显式收回。**
而本仓库的 `DAP_SWJ_Sequence`（`DAP.c:436`，与 ARMmbed 上游逐字相同）
**只调 `SWJ_Sequence()` 就返回**，不做任何方向管理 —— 序列跑到哪
引脚就停在哪。openocd 发的 JTAG-to-SWD 线复位走的是 `0x12` 这条路径。

⚠️ **所以「补方向管理」这个改法方向是对的（`1f95d09`），
但 CherryDAP 证明它不是唯一变量** —— 上游同样这么写，照样能工作。
**别把它当结论。**

### 各层排查结论（都已排除）

| 层 | 结论 | 依据 |
|---|---|---|
| USB 层 | **正常** | 一条命令只回一个包、命令号对得上、无积压错位（对比 pyocd 的 `pyusb_v2_backend`：后台线程收包 + open 时 flush） |
| CMSIS-DAP 命令层 | **正常** | `0x05` / `0x06` 都能正确解析并回真值；对照里 `0x06` 读出 `0x6BA02477` |
| SWD 层 | **`DAP_SWJ_Sequence` 之后全灭** | 一次 51 高就够，所有后续传输 `0b111` |

**已排除的恢复手段**（序列之后全部无效，跑两遍）：
`重新 Connect` / `Disconnect+Connect` / `连续 Connect 两次` / `再补一次完整线复位` /
`256 个高` / `32 次单低脉冲` / `线复位 + 32 个 8 低` /
`nRESET`（`DAP_SWJ_Pins` 与 `DAP_ResetTarget`，固件里是同一段代码） /
**pyocd 全序列 ×1** / **pyocd 全序列 ×2（带预读）**

---

## 现状结论（2026-10-03 最终）

| 工具 | 探针 | 状态 |
|---|---|---|
| **pyocd** | 本探针 | ✅ **烧录 + 校验通过**（`identical 82944 bytes`） |
| pyocd | Horco | ✅ 读正常 |
| openocd | 本探针 | ❌ examination 失败（固件侧） |
| openocd | Horco | ❌ `auto_probe failed`（写 flash 阶段） |

**产品需求（烧录 + 调试）已由 pyocd 满足，openocd 路线按决定放弃。**

⚠️ **遗留的未解释项，不要当成已结案**：
`DAP_SWJ_Sequence` 之后 SWD 失效的**成因仍未定位**。
已知探针侧引脚配置正确（固件自证）、USB 层正常、命令层正常、
而 pyocd 发等价序列就能工作 —— **还差一个没控制住的变量**。
Horco 上 `auto_probe` 的失败同样**未定位**。

**下一步若要继续，唯一有价值的手段是示波器**
（`siglent-sds` MCP，见技能 `sds804xhd-capture`）：
看序列前后的 SWCLK/SWDIO 实际波形。**命令层的推理替代不了引脚上的真实电平**，
这已经是本项目重复犯过多次的错误。

⚠️ **测量时踩过的坑，重复记一次**：
`DAP_SWJ_Pins` 的字节顺序是 **`[值][选择]`**，我按 `[选择][值]` 发了很久，
`10 02 00` 实际什么都没选，**"nRESET 脉冲无效"有一部分是这个错**。
纠正顺序后重测，nRESET 确实无效 —— 但**结论没变**，别再重复这个错。

### 两条已撤回的错误指控（2026-10-03 查证 CMSIS-DAP 规范后）

1. ~~「`DAP_SWJ_Sequence` 把 sequence-info 当成位数，是实现偏差」~~ —— **错**。
   规范原文（arm-software.github.io/CMSIS-DAP，DAP_SWJ_Sequence）：
   `0x12 | Sequence Bit Count | Sequence Bit Data`，bit count 是 **1..256，0 表示 256**。
   **本固件把第一个字节当位数用是对的。**
2. ~~「`refusing to enable sticky overrun detection` 是线索」~~ —— **无效**。
   同一行在一个**能正常读出 IDCODE** 的探针的 openocd 日志里**同样出现**
   （eevblog 上 technix 的 SushiBits One，读出 `ID = 0x20036410`）。
   **它是 openocd 的常规提示，不是错误信号。**

---

## 抓取调试速查（2026-10-03 整理，全部实测过）

### 一、基准验证（**每轮实验前必做**，不OK 就先复位再放弃本轮）

```bash
# ⚠️ 先查残留进程 —— 上一条 openocd 卡死会独占接口，让这轮全部变成假读数
ps -eo pid,comm | grep -Ei "openocd|pyocd"

echo -e "read32 0x5C001000\n" | pyocd cmd -O connect_mode=attach \
    --probe 0123456789 --target stm32h750xx --freq 10000
# 必须回 20036450。不 OK：python3 firmware/tools/dap_probe.py --dev /dev/hidraw5 --reset-target
```

**2026-10-04 注意：这条基准现在本身就不通。** 本探针 3/3 读不出目标，
而 Horco 在同一套线上 3/3 读出 `0x20036450`。所以「本探针不通」是当前的已知状态，
**不是新出现的故障** —— 不要每轮都重新怀疑一遍台面。

### 一·五、探针清单（`pyocd list` 现场取，**别写死唯一 ID**）

| 探针 | VID:PID | 唯一 ID | 备注 |
|---|---|---|---|
| **本仓库 ReimuMoePCB** | `1a86:8019` | `0123456789`（固定） | `/dev/hidraw5`，udev 规则放开了权限 |
| **Horco（新，判决基准）** | `faed:4873` | **每次插拔都变**（`88cc9289`…） | 取基准用这块 |
| Horco（旧） | `faed:4870` | `700414658431` | ⚠️ **被 Windows11 虚拟机 USB 直通占着**，主机侧永远 claim 不上 |
| XRDAP | `0d28:2040` | — | 历史上可用，pyocd 驱动它会 No ACK |

**Horco 唯一 ID 每次插拔都变**，每次用之前先 `pyocd list` 重新取。

### 二、坏状态复现 + 固件自证（不需要示波器，`swd_seq_probe.py`）

厂商命令 `0x80` 纯读寄存器，**SWD 坏掉之后照样能问固件** —— 这是唯一能在坏状态取证的通道。

```bash
python3 firmware/tools/swd_seq_probe.py --mode none        # 只看当前引脚状态
python3 firmware/tools/swd_seq_probe.py --mode high51     # 发一次 51 高，看序列后是否释放
python3 firmware/tools/swd_seq_probe.py --mode fullreset --reps 5
python3 firmware/tools/swd_seq_probe.py --clock 1000      # 1 kHz 把 51 位拉长到约 51 ms
```

输出形如（修复 `1f95d09` 生效的直接证据）：

```
起点        SWDIO cfg=0x03(推挽输出) 电平=1  SWCLK cfg=0x03 电平=0
序列之后    SWDIO cfg=0x08(输入+上拉) 电平=1  SWCLK cfg=0x03 电平=1
```

**判据**：`cfg=0x03` 推挽输出 / `cfg=0x08` 输入+上拉（见 `DAP_config.h`）。
**静态电平区分不了这两种状态**（都是 3.3 V，教训 13），只有 nibble 能分。

### 三、供示波器抓：循环发序列

```bash
python3 firmware/tools/swd_seq_probe.py --clock 1000 --mode high51 \
    --reps 2000 --gap 0.03        # 约 60 秒，序列周期约 81 ms
```

### 四、示波器（SDS824X HD，LAN 5025，不走会闪断的 USB）

接线用 **10× 探头**（1× 会加载总线，历史上产生过伪抖动）：
**CH A → H1.9、CH B → H1.7、地 → H1.5 或 H1.12**。不要碰 H1.1(5V) / H1.3(3V3)。

原始 SCPI：

```
C1:ATTN 10 / C2:ATTN 10      探头倍率
C1:VDIV 1  / C2:VDIV 1       1 V/div
C1:CPL D50 / C2:CPL D50      50 欧姆耦合
C1:TRA ON  / C2:TRA ON       打开通道
TDIV 0.02                    20 ms/div，一屏 200 ms 装得下 51 ms 的序列
TRMD AUTO                    连续采集，不必精确定位触发点
STOP → C1:WF? DAT2 → C1:WF? DESC
```

### 五、波形分析（`scope_analyze.py`）

```bash
python3 firmware/tools/scope_analyze.py c1.csv c2.csv
```

自动给出电压范围、平台中位数、穿越间隔的**中位与离散度**、下冲/过冲占比，
并按**间隔规律性**判定哪个是时钟。

### 六、这轮踩过的坑（每条都浪费过时间，别再踩）

| 坑 | 现象 | 正解 |
|---|---|---|
| `max_points` 给小了 | 返回 **0 点空帧**，看着像「没信号」 | 给 `200000`。**点数为 0 一律先怀疑空帧**（教训 14） |
| 没有时钟活动 | 统计量全是 `****` | 静态信号必须有活动才抓得到，先起序列循环 |
| 用**穿越次数**判通道 | 噪声在阈值中间造出 2 万次假穿越，被误判成时钟 | 比**间隔离散度**：真方波 0.000，噪声 9.075 |
| 忘了发 `DAP_Connect` | SWD 全 `05 00 00`（空实现），看着像「全都不通」 | 先 `02 01` |
| `DAP_SWJ_Sequence` 首字节 | 以为是 sequence-info | 规范就是 **bit count**（1..256，0 表示 256） |
| `DAP_SWJ_Pins` 字节序 | 按 `[选择][值]` 发，`10 02 00` 什么都没选 | 实际是 **`[值][选择]`** |
| **一次失败读会污染后续状态** | 「逐条试恢复手段」全军覆没 | 一条用例**只读一次，读在最后**（教训 22） |
| 自研工具 vs 外部工具 | 同一时刻结论相反 | 自研工具的失败读数不构成硬件结论（教训 20/21） |
---

## 还没解释的一条（别急着下结论）

**`firmware/tools/dap_probe.py` 仍然 20/20 全 `0b111`**，同一根线、同一个目标、同一时刻，
而走 pyocd 的 `target_ident.py` 读得到。**两条软件路径行为不同，机制未定位。**

**已排除：DAP 命令内容。** 把 pyocd 成功时发的那个字节流**原样**通过 hidraw 重发：

```
pyocd 成功包:  05 00 02 08 f0 00 00 00 0f   -> 读出 0x20036450
hidraw 重发:   05 00 02 08 f0 00 00 00 0f   -> 05 00 07  (ACK 0b111)
```

**同一个包、同一个固件、同一条线，两个结果。**
另外把包里的项数从 1 扫到 5（每项都是 openocd 成功过的 DP 读），**全部 `0b111`**，
所以也不是「一个包里的项数」。

**剩下的嫌疑是 USB 传输层（v1 HID vs v2 批量端点），但这一条尚未验证。**

⚠️ **不要引用「v1 和 v2 都能通」** —— 本文档上一版写过这句，**它是错的**：
`pyocd -O cmsis_dap.prefer_v1=true` **没有生效**，debug 日志里 88 行
`[pyusb_v2_backend]`、0 行 HID backend，pyocd 始终走 v2。
尝试用 monkeypatch 强制 v1 的对照实验**也无效**：它连 v2 都跑不通，
而 CLI 走 v2 是好的 —— **又是自己的仪器坏了（见下面第 21 条）**。

**在验证之前不要写「v1 坏了」或「v2 没问题」。** 现在只确定一件事：
**pyocd 走 v2 能读能烧；dap_probe 走 v1 读不到。** 两者之间隔着 USB 路径和调用方式，
还没分清是哪一个。

---

# 历史状态（2026-10-03 之前，已被上面推翻，保留供追溯）

## ~~一句话结论（已作废）~~

~~**除 SWD 读不出目标外，其余功能全部正常。** 探针侧能测的都测完了，
真问题已经从「目标什么时候接管总线」变成「为什么目标不接管总线」。~~

## ~~当前症状（已作废）~~

~~向 STM32H750 发 SWD 请求时，目标**一次都不接管总线**，
ACK 恒为 `0b111`，读回数据恒为 `0xFFFFFFFF`。
换 XRDAP（`0d28:2040`）接同一套线、同一个目标，能读出 `0x20036450`。~~

> **这三条读数全部来自 `dap_probe.py`，而 `dap_probe.py` 就是造出 `0b111` 的那条路径。**
> XRDAP 能读出 `0x20036450` 这一点是真的（pyocd 刚在本探针上复现了同一个值）。

## 最硬的一条证据

**11 个完整传送（每段 46 沿），ACK 窗口（周转 + 3 个 ACK 时钟）
最低电平全部 ≥ 2.83 V —— 目标一次都没拉低过线。**

存档 `firmware/tools/samples/self_ack_window_2026-10-03.txt`：

```
沿#  区间(us)          最低桶   最高桶   含义
  #0  115.471..123.880   -0.800    3.367   start      ┐ 探针自己驱低
  ...
  #6  172.209..180.618    0.000    4.200   stop       ┘
  #7  181.584..189.993    2.867    3.433   park       ┐
  #8  191.095..199.504    2.900    3.633   周转        │ 全是高
  #9  200.646..209.055    2.900    3.633   ACK[0]      │ 目标没动
  #10 210.136..218.545    2.900    3.633   ACK[1]      │
  #11 219.625..228.034    2.900    3.633   ACK[2]      ┘
```

**判据有分辨力**：同一段数据里，请求相位测到 **−0.8 V**、ACK 窗口测到 **2.9 V**，
**两个不同状态** —— 不是「同一个数在两种状态下相同」。

## 已核实无误的部分（逐项有测量，别再查）

| 项 | 证据 |
|---|---|
| 请求帧 | 目标引脚实测 `10100101`，与参考探针同结构 |
| 校验位规则 | 与 XRDAP 逐位一致（**只算 APnDP/RnW/A2/A3 四位，不含 start**） |
| 采样相位 | 两台都在 **frac 0.05~0.45**，区间完全相同 |
| 时钟 | 9.343 µs / 107.0 kHz，50% 占空比 |
| 线复位 | 51 高 / 16 低 / 51 高，线上实测 |
| 引脚释放 | CFG nibble = 0x8 + **PA9 参照脚对照实验**（上升沿同为几十 ns） |
| `DAP_Connect` 端口 | 工具里全部 `[0x02, 0x01]` = SWD |
| 命令层 | `DAP.c` / `SW_DP.c` 逐行核对，与上游 CMSIS-DAP 一致 |

## 已排除的假设

接反、上拉过强（PA9 对照）、过冲压坏目标、时钟频率、周转数、读特定 DP 寄存器、
目标低功耗（connect-under-reset）、厂商固件交叉验证、工具层多塞字节、
`PIN_SWDIO_OUT` 缺掩码、`DAP_Connect` 传错口、**采样时刻**（扫过 0~1.68 µs，35 ns 粒度全 111）。

## 问题已经变了形（重要）

原先记的未决项是「**目标从哪一刻开始接管总线**」。**这个问法是错的。**

既然目标在 ACK 窗口**从未接管**，那么「接管时刻」在本探针上
**没有答案可找 —— 不是还没找到，是这个时刻根本不存在。**

正确问法：**为什么目标不接管？**

## 下一步（需要换探针）

**接上 XRDAP，用同一套判据抓它的 ACK 窗口逐时钟电平**
（1 ms/div、触发 C1 POS 1.65 V、`--pin-diag fill-start` 开流量、
取本时钟前 90%、统计完整传送的 ACK 窗口最低电平）。

两台各一份**同格式**数据后，直接 diff「park 之后第一个时钟」的状态差异 ——
**那才是有分辨力的观测。**

现有存档（两台已各有一份，可直接 diff）：

- `samples/self_ack_window_2026-10-03.txt` —— 本探针，ACK 窗口全高
- `samples/xrdap_fresh_2026-10-03.txt` —— 参考探针，ACK = FAULT

## 台面约束（踩过才知道）

1. **一次只能接一块探针。** 两块探针的 SWD 线不能同时接在目标上 ——
   早先一次「XRDAP 也读不到」的实测是**线还留在本板**造成的，
   不是基准失效。**先确认线接在哪块探针上，再解读读数。**
2. **`--pin-diag fill-start` 开启期间 USB 会超时**（主循环被占满），
   所以流量是否在动**只能用示波器判断，不能用 USB 查询**。
3. **导出宽度不与时基成正比**：1 ms/div 导出过 5 ms（19949 点），
   也导出过 5 µs（5000 点 @1 ns）。**读 `wavedesc` 的 `effective_end_s`
   和 `horiz_interval`，不要靠 CSV 首尾相减推断。**
4. **时基细于 100 µs/div 时导出退化**（200 ns/div 只给 2 ns），
   而时钟周期是 9348 ns —— **看清单个 ACK 边沿这条路走不通**，
   判据必须用粗时基 + 统计量。
5. **CSV 首列是秒**，`load_raw` 已乘 `1e6` 换算成微秒。手写脚本别再乘一次 ——
   我曾因此把 5000 µs 看成 5000 ns，把 516 个噪声翻转当成时钟沿。

## 固件现状

除 SWD 读目标外全部正常：LED/WS2812 灯效、触摸、CMSIS-DAP 命令层、
USB HID、pyocd 兼容性都可用。**已刷入 `cirno_usb_dap_native_runtime.bin`**
（21532 字节，含厂商命令自证 + 自持续流量）。

---

## 结构

- `firmware/dap/`：WCH USBFS/HID 驱动和 DAP 传输适配层；`usb-dap-native-runtime` 是主验证路径。
- `usb-dap-native-runtime` 是同时提供 CMSIS-DAP/SWD 和 WS2812 动画的统一烧录镜像；共享动画由 `firmware/dap/led_animation.c/.h` 持有。
- `firmware/main.c` 仅保留 LED-only 诊断入口，不是统一运行态入口。
- `firmware/cmsis_dap/`：CMSIS-DAP 核心及本板 `DAP_config.h`；SWD 引脚对默认 PB13/PB15（2026-09-28 实测确认），`-DSWD_PINS_REIMU` 时切到 PA5/PA7（见下文「SWD 引脚」）。
- `firmware/tools/`：Linux hidraw 探测和 SWD 波形触发脚本。
- `firmware/tools/SWD_SELFTEST.md`：上电自检流程，用来区分"硬件接线问题"和"逻辑分析仪程序问题"。
- `firmware/tools/TOUCH_SELFTEST.md`：触摸上电自检流程，用来定 `TOUCH_THRESHOLD` 和背光极性。
- `firmware/build/`：Make 生成的 `.bin/.hex/.elf/.map`，不要手工编辑。
- `.agents/skills/`：项目内技能。改灯效前先看索引表。
- `Netlist_ReimuMoePCB_DAPLink_2026-09-23.txt`：`reimu` 分支引脚事实来源；旧网表不要覆盖它。
- `Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt`：`cirno` 分支网表事实来源；板上只有 6 颗 WS2812（`LED3~LED8`），串联顺序为 `LED6 → LED7 → LED8 → LED5 → LED4 → LED3`。旧文件 `..._2026-09-26.txt` 记录的 12 颗是错的，不要再引用。
- `cirno` 灯带数据线实测接在 PA2（网表 `DI` 标的是 PA13/U2.48，与实物不一致，以实测为准）。
- `cirno` 灯带物理串联顺序沿板顺时针：第 1 颗在左下角，依次为左侧、左上角、右上角、右侧，第 6 颗在右下角。动画周期从串联第 4 颗（`LED5`，右上角）起算，按 `4→5→6→1→2→3→4…` 轮播，逻辑索引相对物理索引旋转 3 位。

## 固件构建

SDK 必须使用固定 revision `baef0054588f4826548429ff4e7a9257d752ef2f`：

```bash
git clone https://github.com/openwch/ch32v20x vendor/ch32v20x
git -C vendor/ch32v20x checkout baef0054588f4826548429ff4e7a9257d752ef2f
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=riscv-none-embed- check usb-dap-native-runtime
```

本机没有 `riscv-none-embed-` 时使用 PlatformIO 工具链：
`CROSS_COMPILE=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-`。
Makefile 已强制定义 `CH32V20x_D8W`；不要删除该宏，否则会按 D6 芯片编译。

常用目标：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> check
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> daplink
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> usb-hid-probe
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> usb-dap-native
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<toolchain-prefix> usb-dap-native-runtime
```

上电 SWD 自检镜像（无 USB、无主机，`SWDCLOCK` 默认 100 kHz）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest        # PB13/PB15，本板默认
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest-reimu  # PA5/PA7，reimu 分支
```

两版只有 SWD 引脚对不同，帧内容完全一致，因此可以在同一组焊盘上直接对比。
检测步骤见 `firmware/tools/SWD_SELFTEST.md`，判读脚本是
`firmware/tools/swd_selftest_check.py`。

触摸上电自检（同样无 USB、无主机，把主机从链路里摘掉）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> touch-selftest           # 实时差值
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> touch-selftest-baseline  # 上电基线
```

烧录：`wchisp flash firmware/build/cirno_touch_selftest.bin`。判读步骤见
`firmware/tools/TOUCH_SELFTEST.md`，**定 `TOUCH_THRESHOLD` 和背光极性都必须先跑它**。

选一个灯效烧进去看（`PATTERN` 只决定**上电模式**，默认 0）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> PATTERN=2 all usb-dap-native-runtime
```

`SWDPINS=reimu` 把运行镜像切到 PA5/PA7（reimu 分支那一对），产物文件名会带 `_reimu`
后缀。默认 `SWDPINS=cirno` 就是实测通的那一对。

**不用逻辑分析仪就能验证 SWD 通路**：

```bash
python3 firmware/tools/dap_probe.py --idcode      # 读目标 DP IDCODE
python3 firmware/tools/dap_probe.py --drive 1,1   # 静态拉高两根线
python3 firmware/tools/dap_probe.py --idcode-loop 5 --clock 100000  # 灌真实事务
python3 firmware/tools/dap_probe.py --burst 2 --burst-data zeros     # 硬驱低，验数据通路
```

读到 `0b001` + 合法 IDCODE = 探针到目标整条链路都通；`0b111` = 线上只有上拉、那头没人应答。

| `PATTERN` | 模式 | 观感 |
|---|---|---|
| 0 | `LED_PATTERNICY` | 幽蓝微光，偶尔一颗亮起缓缓褪去（默认） |
| 1 | `LED_PATTERNICY_STEPPED` | 同色但阶梯跳变，偏数字感 |
| 2 | `LED_PATTERN_RAINBOW` | 6 秒一圈的完整彩虹 |
| 3 | `LED_PATTERN_GAMING` | 0.85 秒一圈的高速全彩 |
| 4 | `LED_PATTERN_RIPPLE` | 亮带沿链走过 + 逐颗走查 |
| 5 | `LED_PATTERN_STAR` | **灯带真正全黑**，只有零星一点闪一下（95% 暖黄 / 5% 蓝） |

`LED_PATTERNICY` 与 `LED_PATTERN_STAR` 的根本区别就是范式说的那条：前者是
"每颗灯微弱发光 + 一颗爆发"，后者底色四档全为 0，只有命中的那颗亮。

**怎么选**（24 种组合的完整对照与坑位见技能 `moepcb-led-patterns` 的
`references/cirno-porting.md` 选型指南节）：

| 想要 | 建议 |
|---|---|
| 桌面余光可见 | `PATTERN=0 BRIGHTNESS=1`（默认，已调定） |
| 明确看到颜色流动 | `PATTERN=2 BRIGHTNESS=2` |
| "有东西在动"的提示 | `PATTERN=3 BRIGHTNESS=0` |
| 几乎不亮、偶尔一点 | `PATTERN=5 BRIGHTNESS=0` |
| 仪表 / 数字感 | `PATTERN=1 BRIGHTNESS=2` |
| 光沿身体走过 | `PATTERN=4 BRIGHTNESS=1` |

别用 `PATTERN=0 BRIGHTNESS=0` 表达"暗"——底色 1/255 与全黑难辨，会和
`PATTERN=5 BRIGHTNESS=0` 撞观感。

运行时切换用 `LED_Animation_SetPattern()` / `LED_Animation_NextPattern()`
（摸裙切模式的钩子，`PA4` 上升沿由 `touch_input.c` 调用）。

亮度也是四档运行时变量（默认档 **1**，即建表前的全部数值）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> BRIGHTNESS=3 all usb-dap-native-runtime
```

| `BRIGHTNESS` | icy 底色 | icy 闪烁 | rainbow 底色 | gaming |
|---|---|---|---|---|
| 0 | 1 | 40 | 10 | 25 |
| **1（默认）** | **3** | **65** | **25** | **65** |
| 2 | 6 | 165 | 65 | 175 |
| 3 | 9 | 255 | 175 | 250 |

每样式各有一张表，档位之间**不成比例**；档 0 下 icy 底色只有 1/255，几乎全黑，
这是范式认可的结果（参考同样如此）。运行时切换用 `LED_Animation_AddBrightness()`
（摸头切亮度的钩子，`PC5` 上升沿由 `touch_input.c` 调用）。活动指示不跟档位走，刻意保持高亮。

**活动指示会覆盖图案**：DAP 有流量时灯带显示探针状态，停止约 0.6 秒后自动回到
选中的图案。`gauge 0` = 待机图案 / `1~39` = 橙色蓄力 / `≥40` = 亮脉冲沿链扫 + 一颗超亮。
所以看到脉冲不等于图案被改了。

链接后检查 `.data` 的 flash load address 必须 4 字节对齐：
`rg '^\.data\s+0x.*load address' firmware/build/*.map`。
`firmware/Link.ld` 已显式收编 `.sdata2/.sbss2` 并保留对齐断言；修改链接布局时不能移除它们。

## USB 与主机验证

- 运行态设备是 HID `VID:PID 1a86:8019`，Linux hidraw 写入必须是 65 字节 `[0x00, 64-byte DAP packet]`；不要直接写 64 字节。
- 首次访问若无权限，运行 `sudo firmware/tools/enable_dap_access.sh`，或显式传入正确的 `/dev/hidrawN`。
- 基础验证：`python3 firmware/tools/dap_probe.py --swd`。
- 逻辑分析仪触发：先启动 `sigrok-cli`，再运行 `python3 firmware/tools/swd_trigger.py --count 20`；可用 `--dev`、`--clock`、`--sequence-bits` 调整。脚本不控制目标复位。
- 不要并发运行多个 hidraw 客户端；响应会互相错位。USB 重插/复位后等待 hidraw 节点重新建立再测试。

### 两个 CMSIS-DAP 接口（2026-09-30）

运行态镜像是一个 **2 接口复合设备**，两条路都通到同一个 `DAP_ExecuteCommand()`：

| 接口 | 类 | 端点 | 说明 |
|---|---|---|---|
| 0 | HID `0x03` | OUT `0x01` / IN `0x82`，interrupt 64 B | CMSIS-DAP v1，**和以前逐字节未变** |
| 1 | 厂商类 `0xFF` | OUT `0x03` / IN `0x84`，bulk 64 B | CMSIS-DAP v2，接口名串索引 4 = `"CMSIS-DAP v2"` |

- **线格式是裸 DAP 命令/应答，没有 4 字节头。** pyocd `pyusb_v2_backend.py`
  的 `write()` 直接 `ep_out.write(data)`，OpenOCD 的 cmsis-dap 驱动同样如此；DAPLink 自己
  在这个接口上加的那 4 字节头是它的私有扩展，不是 CMSIS-DAP v2 标准。**加了头会主动坏事**：
  pyocd 在 v1/v2 都有时**默认优先选 v2**（`dap_access_cmsis_dap.py` 的 `_get_interfaces`，
  除非设 `cmsis_dap.prefer_v1`），带头的 v2 接口会被选中然后一个字节都答不出来。万一真遇上，
  逃生口是 `--prefer-v1`，HID 那条路一直可用。
- **一次 USB 包 = 一条 DAP 命令。** 主机先问 `DAP_Info(0x04)` 拿包长然后绝不超；那个值是
  `DAP_PACKET_SIZE`（64），也正好是端点 `wMaxPacketSize`，所以 ISR 里不需要重组，只要
  在下一个包覆盖之前把 `USBFS_EP3_Buf` 拷出来。`usb_dap_v2.c` 里有 `#error` 盯着这个等式，
  谁改了两边任何一个数字都会编译失败。
- 描述符改动全部在 `#ifdef REIMU_DAP_V2` 里，只由 runtime 镜像打开（`RUNTIME_DEFS`）。
  其余目标（`usb-hid-probe`、`usb-dap-native`、`daplink`、各自检镜像）不链接 `usb_dap_v2.c`，
  描述符逐字节和以前一致。
- Linux 上 v2 是厂商类批量端点，pyocd 用 libusb 走，权限问题和 hidraw 不是一回事；
  出现 `EACCES` 时照 pyocd 的提示装 udev 规则。**Windows 上这个接口需要绑 WinUSB**（Zadig
  或厂商 INF），本仓库没有提供 INF。

## 硬件映射与烧录

- USB：PB6=D-、PB7=D+，不是 PA11/PA12。
- SWD 输出：见下文「SWD 引脚」。目标是 `CLK_O` 经 R10、`DIO_O` 经 R12 到达 H1 焊盘。目标复位未连接，`U2.8/NRST` 只复位探针主控。
- H1 测量点：H1.7=CLK_O、H1.9=DIO_O、H1.5=GND。
- **H1（U6）完整针脚**（2×6 排针，据 `Netlist_CirnoMoePCB_..._2026-09-27.txt`）：

  | 针 | 网络 | 针 | 网络 |
  |---|---|---|---|
  | 1 | 5V（经 F2） | 7 | **CLK_O** ← SWCLK |
  | 2 | R6→PA9 | 8 | R13→PC10 |
  | 3 | 3V3（经 F4） | 9 | **DIO_O** ← SWDIO |
  | 4 | R7→PA10 | 10 | R15→PC11 |
  | 5 | GND | 11 | R14→DIR_O |
  | 6 | R11→PA8 | 12 | GND |

  2/4/6/8/10/11 是 GPIO，**别把目标电源接到这些针上**。给外部目标供电用 1（5V）或 3（3V3），
  共地用 5 或 12。接线若把 CLK/DIO 接反，协议读到的就是目标的另一根脚，现象和"没接目标"
  完全一样（ACK 恒为 `0b111`），无法从结果区分。
- 目标 ARM 芯片不使用 WCH RISC-V 调试协议。
- **触摸输入（cirno 分支）**：三路电容触摸已实现，见 `firmware/dap/touch_input.c`。
  引脚是 **PA4(裙，AIN4) / PC4(胸，AIN14) / PC5(头，AIN15)**，各串 1kΩ 接裸铜箔焊盘
  （cirno 网表 `TC_1/TC_2/TC_3`）。`PC2/PC3` 在 cirno 网表里是单脚空网络，不是触摸脚
  ——AGENTS.md 早前"饰品=PC2、裙=PC3"是 **reimu 分支**的记录。
  测量方法照搬 ADCTouch（内部上拉充电 + 采样保持电容分压），上电
  `Touch_Input_Calibrate()` 记基线（500 次采样），运行时 20 次采样 / 20 ms 一次。
  **`TOUCH_THRESHOLD` 是全固件唯一一处必须上机实测才能定的数**，
  不要靠推理改默认值（同「SWD 引脚争议」那条规矩）。
  `Touch_Input_Baseline() / Raw() / Delta()` 三个访问器就是为重新标定留的，
  运行镜像里没人调用（会被 `--gc-sections` 丢掉），所以有专门的显示镜像：
  `firmware/tools/TOUCH_SELFTEST.md`。
- 触摸语义（照参考 0002 Cirduino）：头=**上升沿**切亮度档、胸=**电平**持续 angry、
  裙=**上升沿**先 `acknowledge()` 再切图案。上升沿 flag 只在松开时清，按住只触发一次。
  服务在主循环里调用，**绝不放中断**（ADC 转换是阻塞的）。
- 背光单色 LED 在 **PA6**（网表 `LED ; U2.22`），驱动是 `firmware/dap/backlight.c`。
  极性按参考板 LED0 取低电平点亮，**网表读不出来**（该网只有 U2.22 一个脚，元件表里
  没有这颗 LED），所以同样是实测决定：烧 `touch-selftest`，看上电头 4 秒背光亮在
  哪一段，亮在 `Set(1)` 那两段就加 `-DCIRNO_BACKLIGHT_ACTIVE_HIGH=1`。
- **全局情绪 morph 层已实现**（`angry`）：在 `LedUpdate()` 内把 `cmd_hue` morph 向 353°
  并把 `cmd_sat/cmd_val` 抬到不低于 gauge，**只改 `cmd_*`**，不绕过追従写 `raw_*`。
  `cold/heat/drunk` 留接口未实现；`pulsation` 刻意不做。
- **`acknowledge()` 是非阻塞的**（`LED_Animation_Acknowledge()`）：只置帧计数，由
  `LED_Animation_Service()` 按 10 ms/帧推进 6 帧（背光亮 + 灯带全灭 60 ms）。
  阻塞 60 ms 会卡住 USB 和 DAP。期间覆盖活动指示和图案，这是参考板行为。
- 通过 USB ISP 烧录时让芯片进入 `4348:55e0` bootloader；`wchisp` 每次 USB 会话只执行一个操作，已进入 bootloader 后直接烧录对应分支镜像：`reimu` 使用 `firmware/build/reimu_usb_dap_native_runtime.bin`，`cirno` 使用 `firmware/build/cirno_usb_dap_native_runtime.bin`，不要先执行 `probe`。

## SWD 引脚（2026-09-28 实测确认）

两套网表对同一块板给出不同的 SWD 引脚。**实测已经判决：PB13/PB15 是本板的**，
`DAP_config.h` 的默认已按此设置（`-DSWD_PINS_REIMU` 保留给 reimu 分支）。

| 来源 | SWCLK | SWDIO |
|---|---|---|
| `Netlist_CirnoMoePCB_..._2026-09-27.txt` | `CLK_O` = R10.1 + **U2.36 = PB13** | `DIO_O` = R12.1 + **U2.38 = PB15** |
| `Netlist_ReimuMoePCB_..._2026-09-23.txt` | `CLK_O` = R10.1 + U2.21 = PA5 | `DIO_O` = R12.1 + U2.23 = PA7 |
| `DAP_config.h` 默认（现） | **PB13** | **PB15** |

封装引脚号依据 CH32V208 数据手册：PB12=35、PB13=36、PB14=37、PB15=38、PA13/SWDIO=48；
`reimu` 网表里 `PB15 ; U2.38` 与此吻合。`cirno` 网表里 PA5=U2.21、PA7=U2.23 是**单脚网络**，
在本板上接不到任何东西。

**注意这份网表在灯带上也有同类偏差**（`DI` 标 PA13/U2.48，实测 PA2），所以别靠推理改引脚，
要靠实测。判据与方法见 `firmware/tools/SWD_SELFTEST.md`。

实测证据（逻辑分析仪接 H1.7 / H1.9）：

- 固件把两根线设成任意静态电平，焊盘侧逐位跟随（0↔1），零跳变；
- 主机发 SWD 时 H1.7 出现干净方波，周期稳定；
- 真实 DAP 事务下 H1.9 每 110 个时钟一个低脉冲，周期零抖动。
  110 正好是一次事务的长度：64 线复位 + 8 请求 + 1 周转 + 3 应答 + 34 退避。

`DAP_config.h` 里 SWDIO 的方向切换必须按引脚号选 `CFGLR`/`CFGHR`：0-7 在 `CFGLR`，
8-15 在 `CFGHR`。PB15 走错寄存器的话引脚会一直停在输入模式。

### 已与能读通目标的参考实现逐条核对一致的部分（2026-09-30）

拿一份**能正常读出 IDCODE 的同类探针实现**对照过，下面五项完全一致，所以它们不是当前故障的
来源，排查时不必再怀疑：

| 项目 | 现状 |
|---|---|
| SWCLK / SWDIO 引脚 | PB13 / PB15 |
| 方向切输出 | `CFGHR` nibble = `0x3`（推挽 50 MHz） |
| 方向切输入 | `CFGHR` nibble = `0x8`（输入 + 上拉） |
| 驱位前的掩码 | 每一位（APnDP/RnW/A2/A3/数据相位）都先 `& 1` |
| 请求帧 | 8 个时钟：start/APnDP/RnW/A2/A3/parity/stop=0/park=1，校验位取 LSB |

**这条结论的意义：「SWD 协议层写错了」这条线可以关掉了。** 故障若在探针这一侧，只可能在
USB 传输层、命令层或电气环境里，不在位时序里。

顺带一条差异：**参考实现在 SWCLK 低电平期间采样** SWDIO（下降沿之后立刻读），我们原来在
上升沿之后加两拍延时再读。

~~ARM DP 在上升沿后更新输出并保持到下一个上升沿，所以两个位置都在有效窗口内，参考实现的
余量略大。这不是已知故障。~~

**2026-10-01 更正并已实测：这不是"余量略大"的问题，是余量为零，而且改成上游位置也没修好。**
`PIN_DELAY()` 约等于半个时钟周期（100 kHz → 4.76 µs，实测 105 kHz 印证），所以原采样点落在
t = 2×DELAY = **下一个下降沿**，即"这一位保证有效的最后一刻"。已按上游改成下降沿之后采样
（提交 `963c44a`），**烧进去实测 60/60 全 `0b111`，假设被推翻**。

理由记在提交里，免得再走一遍。**但这条差异本身仍然值得知道**：它是我们与参考实现之间
唯一一个已经定位到、能一笔说清、且改起来只有一行的 SWD 层差异。将来若还要查，剩下的
差异空间就集中在 SWDIO 释放与周转那一段。

### 示波器实测：探针侧已在硬件上验证通过（2026-09-30）

用 SDS824X HD（1 GSa/s、10× 探头、**LAN 5025**，不经过那条会闪断的 USB）逐项测完，
**探针这一侧不再有任何未验证项**：

| 项目 | 实测 | 结论 |
|---|---|---|
| 请求字节 `0x0E` 上线 | 两段各 1 个时钟的低电平，间隔 **4 个时钟** | 就是 `10111101`，`& 0x1U` 掩码修复**硬件级确认** |
| 位与时钟对应 | 每个数据位恰好 1 个 SWCLK 上升沿 | 正确 |
| SWCLK 质量 | 0↔3.300 V，半周期 45.153/45.227/45.334 µs | **抖动 0.40%** |
| PB15→R12→观测点 | 固件硬驱低读回 **0.00 V**、硬驱高读回 **3.30 V** | 通路完好 |
| 读取时序 | turnaround 1~4 × 三种请求字节 × 数百次，ACK 恒 `0b111` | 不是变量 |
| 实际时钟 | 请求 10 kHz → 实际 **11.05 kHz** | 快 10.6%，次要问题 |

**在两个不同目标上都做了同样的验证**：STM32F103，以及一块刚被 DAPLink 烧过、确定完好的
STM32H750 —— 两次都抓到正确的 `10111101`。

#### 「时钟沿不干净」这条线索已作废

FX2 LA 报的「100 kHz 方波周期散在 8~15 个样本」是**它自己的问题**，不是板子的：
LA 输入是 1 MΩ，而我们释放 SWDIO 时开的是弱上拉，1 MΩ 挂上去刚好把节点拖到阈值附近。
示波器用 10× 探头（10 MΩ）测，抖动只有 0.40%。**以后不要用 1× 探头量 SWD 线。**

#### 最重要的一条：`0b111` 本身没有分辨力

`0b111` 是「那头没东西」的**默认答案**。把 SWD 线从目标上**拔掉**，读数**一模一样**。
所以任何 `0b111` 在没有旁证时都不能当结论用 —— 它无法区分：

- 目标不应答
- 线没接到目标的脚上
- 探针根本没在驱动（USB 上应答正常，但 SWD 引脚是空的）

**本项目因此作废了至少五次对照**，包括「厂商固件也回 0b111」和「Horco 也回 0b111」。
**唯一有效的那一次**是 Horco 接 F103、示波器确认它确实在驱动（172 个上升沿、3.874 µs 周期）
时读到的 `0b111` —— 那一行有效，指向 F103 目标/接线侧。

**规矩（`firmware/tools/CROSSCHECK.md` 已同步补上）：**

1. 引入任何新通道后，**先证明它真的在驱动** —— 示波器上看到时钟和数据位才算
2. **做一次「拔线对照」**：拔掉目标重读，结果若完全一样，说明这次读数没有分辨力
3. 这两步不能省。省掉就是拿坏通道当证据，本项目栽过五次，其中三次差点得出完全相反的结论

### SWD 时钟标定

`DELAY_SLOW_CYCLES` 已按实测标定为 **10**（厂商默认 3 是 ARM 上寄存器计数器的成本，
这里是内存里的 `volatile`，每次迭代约 18 周期）。标定前请求 1 MHz 实际只有 286 kHz，
标定后 800 kHz；100 kHz 从 32.8 kHz 回到 105 kHz。本板 SWD 时钟上限约 **2 MHz**
（那时 GPIO 写本身就要 48 周期/bit），再高的请求兑现不了。改这个常数后必须用逻辑分析仪
在 H1.7 上复测，别只看 `DAP_SWJ_Clock` 返回成功。

- **`PIN_SWDIO_OUT` 的 `& 0x1U` 掩码是必需的，改的时候别删。** 2026-09-28 在目标芯片的 SWDIO 引脚上抓到的：读 DP IDCODE（请求字节 `0x0E`）在线上是 `11111101` 而不是 `10111101`，APnDP 位被驱高，于是**每一次 DP 读都被目标当成 AP 读**。四个请求字节实测：`0x0E` 丢 APnDP、`0x0C` 丢 APnDP 和 RnW、`0x03` 和 `0x00` 恰好正确。
  根因：上游 CMSIS-DAP 的 `PIN_SWDIO_OUT` 写的是 `if (bit & 0x1U)`，移植时漏了掩码。调用方是把整字右移后传进来的（`bit = request >> 0`、数据相位 `val >>= 1`、`SWD_Sequence` 同样），没有掩码就变成"后面还有没有非零位"，编译器顺势把 `request >> 0` 折叠成整个 `request`。
  **同一个 bug 也毁掉了自检签名**：`SWD_Sequence` 的 `0xA5` 会整字节发成全 1。判据是**在目标那端**看原始波形——焊盘旁有 100+ 次/毫秒的阈值抖动，会把这个问题完全遮住。

- **`PIN_SWDIO_OUT_DISABLE()` 写 CFG 低四位 `0x8` 是对的，别当成 bug 改掉。**
  SDK 里 `GPIO_Mode_IPU = 0x48` / `GPIO_Mode_IPD = 0x28`，低四位都是 `0x8`
  （MODE=00 输入、CNF=10 带上下拉）。CH32V20x **没有 `INPU` 寄存器**，上下拉方向由
  **ODR 位**决定——SDK 的 `GPIO_Init` 就是用 `BSHR`/`BCR` 设 ODR 实现的。释放顺序
  （先 `BSHR` 令 ODR=1 选上拉，再改 CFG）是对的。
  查证方式：`grep -n "INPU" vendor/ch32v20x/**/ch32v20x_gpio.h` 返回空，
  `ch32v20x_gpio.c` 里 IPD 写 `BCR`、IPU 写 `BSHR`。
- 顺带记一条已验证的算术事实：`parity` 在源码里是 `+= bit` 而 `bit` 是整个右移后的字，
  不是单比特，所以 `parity` 不是 popcount。但它 **LSB 恰好等于 popcount 的奇偶**
  （每个 `request>>k` 的奇偶性只由第 k 位决定，求和进位不进 LSB），所以掩码修好之后
  请求相位和数据相位的校验位都是对的。**不要因为看到"不是 popcount"就去改它。**
- **2026-09-30 补充：USB 传输层和命令层已排除。** 新增了 CMSIS-DAP v2 批量接口之后
  （见「两个 CMSIS-DAP 接口」），pyocd 自动改走 v2 这条**完全独立的传输代码**，结果失败点
  和 v1 一字不差：`dap.py:257 connect() → read_idr()`，ACK 恒 `0b111`。两条不同的 USB 通路
  喂给同一个 `DAP_ExecuteCommand()` 得到同一个失败点，所以 USB 传输、报文长度、应答错位、
  命令层都不可能是原因。**再往里查只剩 SWD 位时序和电气环境。**

## 判决基准：用第二块探针读同一套线

**2026-09-29 结论：目标板和 SWD 接线都没问题，故障在本探针这一侧。**

这条是**同时刻**测出来的，不是拿历史读数对比：Horco（`faed:4870`，标准 CMSIS-DAP v2）
和本探针同时插在总线上，SWD 线接同一套，Horco 读 F103 立刻得到：

```
1000000 Hz  IDCODE=0x1BA01477   厂商位=0x477(ST)  器件位=0xBA01(STM32F1)
 100000 Hz  IDCODE=0x1BA01477
  10000 Hz  IDCODE=0x1BA01477
```

同一时刻、同一两根线、同一个目标，本探针 370 次读全部 `05 00 07`（ACK 0b111），
10 kHz / 100 kHz / 1 MHz、带不带线复位、任意发包节奏都一致。
**换一块别人做的探针读同一套线，是这套排障里唯一能一刀切开"探针 / 目标"的东西，
缺了它就只能推理，很容易把固件 bug 和硬件问题互相误判。** 工具 `firmware/tools/ref_probe.py`。

把这件事当台面流程做（要哪块硬件、怎么刷、接线怎么换、判读表、已知的坑）在
`firmware/tools/CROSSCHECK.md`。核心一条：**先证明参考探针这条通道能读出
`0x1BA01477`，再用它对本板下结论**；反过来会拿坏通道当证据。

### `dap_probe.py` 曾多塞一个字节，读的是 DP_ABORT 不是 DPIDR（2026-10-02 已修）

`dp_transfer()` 构造的报文是 `[0x05, index, count, 0x00, <请求字节...>]` ——
**中间那个 `0x00` 是多余的**。CMSIS-DAP 的 `DAP_Transfer` 只有 **3 个头字节**，
之后紧跟每项的请求字节。依据是 pyocd 的实际构造
（`probe/pydapaccess/dap_access_cmsis_dap.py:321-346`，包长公式 `self._size - 3 - ...`）。

后果不是报错，是**静默读错寄存器**：

| 字段 | 固件实际读到的是 |
|---|---|
| Transfer Count | byte2 = `len(ops)` ✅ |
| request[0] | byte3 = **那个多余的 0x00** → DP **写** offset 0x00（DP_ABORT） |
| request[1] | byte4 = 原本想发的第一个请求 |
| 最后一个请求字节 | **根本没被读** |

**硬件级证据**：修复前在 SWD 线上抓到请求帧 `10000001`，正是 `request = 0x00` 的编码
（APnDP=0 RnW=0 A2=0 A3=0 parity=0 stop=0 park=1）。
修复后同一命令的线上帧变成 `10100101`（= `0x02`，DP 读 DPIDR）。

**所以本项目此前所有 `--dp-loop` / `--dp-scan` / `--turnaround-scan` 的 ACK
都是在读「一次 DP 写」的应答，与 DPIDR 无关。** 引用那些 ACK 分布时要记得这一点。

同时修掉 `--idcode` 的三条路径：原先发 `0x0E 0x0E`（两次都读 RDBUFF，
**DPIDR 那一拍从来没被投递过**），改为 `0x02 0x0E`（先投递 DPIDR 读，再取回 RDBUFF）。

### 探针侧已逐项核对无误（2026-10-02，线上实测）

| 项目 | 实测 | 依据 |
|---|---|---|
| 线复位 | 51 高 → 16 低 → 51 高 | ADIv5 §3.1.1；对应 `dap_probe.py:260-262` |
| 时钟频率 | 105.62 kHz（请求 100 kHz） | 周期 9.468 µs |
| 时钟占空比 | 50% | 段宽 4.6~4.9 µs 严格交替 |
| 请求帧 | `10100101` | 与 `SW_DP.c:181-197` 的编码逐位一致 |
| 单次传输时钟数 | **46** | = 8 请求 + 1 周转 + 3 ACK + 34 退避，与 `SW_DP.c:290` 协议错误路径精确吻合 |

`DAP.c:821` 在 ACK != OK 时 `break`，所以 `Transfer Count=2` 只发一次传输是**上游规范行为**，
不是 bug。响应 `05 00 07` 里的 `00` 是「完成传输数」，`07` 是 ACK。

**接回目标与拔掉目标的线上波形逐位相同**（46 沿、`10000001` + 38 个 1）。
按规矩这不携带信息，但它证明一件事：**目标对这两根线毫无影响**。
下一步仍需「接上后读数与拔线不同」的证据 —— 见「判决基准自己也会失效」一节。

### 已经排除的（别再走一遍）

- ~~**SWCLK / SWDIO 接反**~~ —— **这条排除本身不成立，作废（2026-10-02）。**
  当初的依据是「7↔9 对调，两种接法都 `0b111`」，而 `0b111` 是没接目标时的默认值，
  **两种接法给出同一个数，这个读数没有分辨力**，排除不了任何东西。
  **实测接线是对的**（见下面「示波器通道归属」一节）。
- **`SWJ_Sequence` 被写坏**：与 ARM CMSIS-DAP / DAPLink 源码**逐字相同**。
  `DAP_SWJ_Sequence` 本来就一定产生时钟（规范原文 "Sequence generated on SWDIO/TMS
  **with clock @SWCLK/TCK**"），info 字节 bit1 不是时钟使能。
- **释放方向没生效**：`PIN_SWDIO_OUT_DISABLE` 的 `BSHR`→CFGHR `0x8` 序列确实在生成代码里。
  CFG nibble `0x8` = `GPIO_Mode_IPU`（`0x48`）的低四位，写对了。
- **`clock_delay` 为 0**：`CPU_CLOCK=96000000`、`IO_PORT_WRITE_CYCLES=2`、
  `DELAY_SLOW_CYCLES=10`，100 kHz 算出 48，实测 105 kHz，延时在生效。
- **DAP 命令层有缺陷**：pyocd trace 里每条命令的应答首字节都回显正确，
  `DAP_Transfer` 应答格式 `05 <count> <ACK>` 也是标准的。
- **USB 应答错位**：9 条命令首字节全对，0 错位。

### ~~唯一的活线索：写有应答、读没有~~ —— 已作废（2026-10-01）

**这条假线索是本项目最贵的一次错误，代价是两天。**

**pyocd 驱动本探针时目标回 `FAULT ACK (0b100)`，本探针的 DP 读一律 `0b111`。**
`0b100` 意味着**目标认出了帧**，所以 SWD 通路是通的；`0b111` 意味着目标没认出帧。
而 pyocd 的第一条传输是 DP **写**（`0x00`，写 ABORT），本探针发的是 DP **读**（`0x0E`）。

**写有应答、读没应答，这个不对称是唯一还没解释的现象。** 硬件故障不会挑 RnW 位。

#### 作废理由：那两个读数根本不是线上的读数

`DAP_Transfer` 按 `DAP_Data.debug_port` 分派，而这个值只由 `DAP_Connect` 设置。
**没有先发 `DAP_Connect` 就发 `DAP_Transfer`，会落到 `default:` 分支的 `DAP_Dummy_Transfer`**，
它的整个应答就是三个字节 `05 00 00` —— `response_value` 的初值，**固件常量，不是线上读数**。

抓 pyocd 每一个收发包直接看得很清楚，日志是 `DAP_Info` → `DAP_SWJ_Clock` → 直接
`DAP_Transfer`，**从头到尾没有 `02` 开头的 `DAP_Connect`**：

```
TX 05 00 03 08 00 00 00 00 04 00 0f 00 10 06     <- pyocd 自己的三传输包
RX 05 00 00                                      <- 空实现的签名
```

把 pyocd 那条包原样重发，只改有没有 `DAP_Connect`：

| | 应答 | 含义 |
|---|---|---|
| 不发 `DAP_Connect` | `05 00 00` | 完成 0 次，ACK 是初值 → **空实现** |
| 发了 `DAP_Connect` | `05 00 07` | 真实传输，`0b111` |

**所以 pyocd 报出来的 FAULT、No ACK、`Unexpected ACK '0'` 全部来自空实现路径。**
「写有应答读没应答」这个不对称是拿 pyocd 的空实现读数和我们工具的真实读数在对比
——两条不同的代码路径。**读和写没有不对称。**

**包格式顺带确认是对的**：`DAP_ProcessCommand` 会先把 request 指针推过命令 ID，
所以 `DAP_SWD_Transfer` 里那句 `request++; // Ignore DAP index` 跳的其实是
**DAP Index 字节**，Transfer Count 落在包里的第 3 个字节，与 CMSIS-DAP 规范一致。

**规矩：任何 ACK 读数之前，先确认 `DAP_Connect` 发了。** 本项目自己的工具
（`dap_probe.py`）每条路径都发，所以它的读数一直是真的。

（下面这张穷举表当时全部无解，现在知道**为什么无解了**：其中一半的读数来自空实现。）

| 维度 | 试过的值 | 结果 |
|---|---|---|
| 时钟 | 1 MHz / 100 kHz / 10 kHz / 1 kHz / 100 Hz | 全 `0b111`（10 Hz 超时） |
| A2A3 组合 | `00` `01` `10` `11`（四个 DP 寄存器） | 全 `0b111` |
| 传输次数 | 1 次 / 2 次 posted read | 全 `0b111` |
| 线复位 | 8 / 64 / 128 / 255 个时钟，1～3 次 | 全 `0b111` |
| 周转 + 数据相位 | `cfg` 0x00～0x07（周转 1～4 × 有无数据相位） | 全 `0b111` |

**唯一的收尾手段是看线上的请求位序**：请求字节在芯片引脚上应该是 `10111101`
（0x0E = 起点 1 / APnDP 0 / RnW 1 / A2 1 / A3 1 / 校验 1 / 停止 0 / park 1）。
**如果错位一格，目标的解读就全变了。** 逻辑分析仪（FX2 8ch）夹在 F103 的 SWDIO
引脚本体上即可，不需要别的仪器。

## 方法教训（比结论更值钱）

### 第 20 次（2026-10-03，代价最大的一次）：症状来自自己的工具

**症状**：`dap_probe.py` 对 STM32H750 报 ACK 恒 `0b111`。基于它，
本项目从「请求帧错」一路查过采样相位、周转、线复位、引脚释放、过冲、
PA9 参照脚，写了十几节档案，**最后得出「目标一次都没接管总线」**。

**真相**：同一根线、同一个目标，`pyocd` 直接读出 `DPIDR=0x6BA02477`，
`target_ident.py` 也读出 `0x20036450`，并且**用它烧录成功**。

**机制尚未定位**（**这条不要跳过**）：
不是 USB 接口的锅（v1 和 v2 都能通），时钟也不是（同一固件 pyocd 在 10~100 kHz 都能通）。
待查的差异是命令构造：posted read vs 单次传送、命令顺序、是否发 `DAP_SWD_Configure`。

**这次的错误比前 19 次更深一层**：前 19 次是「通道没验证就下结论」，
第 20 次是**「读数的那台仪器就是坏的，而它是本项目自己写的」**。
凡是本项目自研的诊断工具，它的读数**默认不可信**，必须先有一条外部路径能出正确结果，
才能拿它的失败读数去论证任何硬件结论。

**判据（补进第 1 条硬规矩）：**

> **自研工具的「失败」读数不构成硬件结论。**
> 要论证「硬件有问题」，**必须至少有一条非自研路径**（pyocd / openocd / 厂商工具）
> 在同一台面上给出同一个失败结果。**只有自研工具说失败，什么都没证明。**

本项目在这条上栽了两次形状相同但更极端的：
一次是 `dap_probe.py` 的 `0b111`（本次），一次是「pyocd 撞 `DAP_Dummy_Transfer`」——
**两条都是把工具的读数当成了线上的物理事实。**

### 第 21 次（2026-10-03）：把一个坏掉的对照实验当成结论

**症状**：上一条想判定「v1 HID 是否也通」，用 monkeypatch 强制 pyocd 走 v1 接口。
结果 **v1 和 v2 都报 `Unexpected ACK '5'`**，看着像「两条路都坏」。

**没用的原因**：`pyocd cmd` 走 v2 是**通的**。所以**是我的 harness 坏了**，
不是探针坏了。

**判据（这次能抓住它，靠一条很朴素的检查）：**

> **对照实验必须先证明它在「已知能工作」的那一侧能工作。**
> 强制 v1 的实验里，v2 那一格是**对照格**，它给出失败，
> 说明实验装置坏了 —— **先修装置，再读数据。**

第 20 条说「自研工具的失败读数不构成结论」；
这条是它的另一半：**自研实验装置的成功读数同样不构成结论。**
两者都是同一个错误：**没先验证仪器，就拿它的输出当事实。**

### 第 22 次（2026-10-03）：会自我污染的测量过程，长出了一张很像样的表

openocd 定位那一轮做出了 `bisect_state.py` 的二分表：`k=0..7 全 OK`、
`k=8,9,10 突然变 0b111`、`k=11 又恢复 OK`。**转折点干净、读起来很有说服力，
于是据此宣布找到了根因，还写进了文档。**

**它是错的。** `clean_ab.py`（每轮复位目标、中途不读、每条用例跑两遍）重测后：

- **任何一条 `DAP_SWJ_Sequence` 之后都失效**，包括被当成解药的 `12 08 00`；
- 两列结果都可复现，所以不是噪声。

**这张二分表错在测量过程本身污染了自己的数据**，两个独立的机制：

| 错误 | 后果 |
|---|---|
| 脚本每轮读两次（DPIDR + AP 读），而**一次失败的读会让后续状态更糟** | k≥1 的结果是在「被自己读坏的」状态上取的，那条曲线不反映序列的影响 |
| 跑表之前基准就已经在漂移（openocd 跑过之后 pyocd 也读不到，DPIDR 出 `0xfffe053f`） | 整张表可能横跨若干个不同的物理状态 |

**判据（两条都要满足，缺一条表就不成立）：**

> 1. **一次用例只能读一次**，读在最后。「逐条试恢复手段」这类实验必须如此。
> 2. **每轮开头核对基准**，不 OK 就标作废、不产出数据。
>    本项目的基准 = `pyocd cmd read32 0x5C001000` 回 `0x20036450`。

**而且即便两条都满足，还必须每条用例**跑第二遍**看可复现性——
`clean_ab.py` 的两列一致才让「8 低也是坏的」这个结论站得住。

**注意第 20、21 条说的都是「仪器没验证就下结论」；
这条是它们的变种：仪器验证过了，但**测量过程本身**改变了被测对象。**

### 第 23 次（2026-10-04）：残留进程把「设备被占」伪装成「三种模式全不通」

**症状**：跑 `connect_mode` 对比矩阵（`under-reset` / `pre-reset` / `attach`），
**三轮全部报 `Unable to claim interface for probe 0123456789`**。
读起来就是「本探针在所有连接模式下都认不上了」——一个看起来很干净的结论。

**真相**：一条 12:18 启动的 `openocd -d3` 卡在 `dap init` 的**无限重试**里
（ADIv5 层遇到非 OK 的 ACK 会一直重试），**98.7% CPU 连续跑了 5 分钟**，
独占了 USB 接口。外层 `timeout` 把它掐掉了，**但设备句柄还攥在它手里**。
清掉残留进程后重跑同样的矩阵，结果完全不同（`under-reset` 和 `pre-reset` 都通了）。

**为什么这条特别危险**：`Unable to claim interface` 是一个**看起来像硬件/固件问题的错误**
（设备认不出来），实际上只是「有人正拿着它」。它不报错、不降级、不重试——
**只是安静地让所有后续测量变成同一个假读数。**

**判据（加进硬规矩）：**

> **任何「设备认不出来 / claim 失败 / 超时」类错误，先 `ps` 查残留进程，再解读。**
> 上一条工具留下的进程会污染后面**一整批**测量，
> 而这批测量在读数上看起来高度一致（都失败），**一致性本身就是伪装**。
>
> 配套：**启动长时工具必须用 `timeout -k`**（`-k` 才是真杀 SIGKILL），
> 超时后立刻 `ps` 确认没有残留。

**教训形态**：第 20 条是「仪器本身是坏的」，第 21 条是「对照实验的装置是坏的」，
这条是「**上一轮的残留把这一轮的装置弄坏了**」——三者共享同一个内核：
**你拿到的数不对时，先怀疑「谁正拿着这台仪器」，而不是先怀疑被测对象。**

### 已作废的假线索（查了很久，全部是测量/推理错误）

| 假线索 | 作废理由 |
|---|---|
| 写有应答、读没应答 | pyocd 撞 `DAP_Dummy_Transfer`，读数是固件初值。见上文 |
| H750 侧没应答（2026-09-30 我自己下的结论） | 拿 Horco 在 **F103** 上的可信记录去论证它在 **H750** 上也可信。同一个错误 |
| 本探针没有目标复位线 | **已不成立**。PA3/R14/H1.11 已实现，见下 |
| 时钟沿不干净是原因 | FX2 LA 的 1 MΩ 输入和 40 kΩ 上拉分压造成的伪抖动，示波器 10 MΩ 下抖动仅 0.40% |
| 读采样时刻太晚 | 烧进去实测 60/60 全 `0b111`，假设推翻（提交 `963c44a`） |
| 时钟过冲打坏了目标输入 | XRDAP 实测同样是 4.60 V 峰峰，不是差异来源 |
| **SWCLK / SWDIO 接反**（2026-10-02，当天连下两次「已确认」） | 全部源于**采信了示波器通道标注**。实测 CH2 才是时钟、CH1 是数据，标注是反的。**接线一直是对的**。见下节 |
| **`DAP_PACKET_COUNT = 1` 导致 openocd 流水线退化**（2026-10-04） | **代码级反证**：openocd 在 count=1 下是严格同步的（`cmsis_dap.c:914`），我们的丢包路径根本不会被触发。改成 4 之后 **pyocd 一起坏**。实测丢包计数 `req=0 resp=0` |
| **`1f95d09` 的方向管理是 openocd 失败的原因**（2026-10-04） | **整段移除、重编译、刷机、在已验证健康的目标上重测，pyocd 仍 3/3 失败**。提交 `1676642` 已恢复该修复 |
| **「CherryDAP 报 `DAP_PACKET_COUNT = 32`」**（我自己写错的） | CherryDAP 是 **8**（`grep "=32"` 零命中）。报 32 的是 Horco。而且 `MIN(3,8)` 与 `MIN(3,32)` 行为一样，这个数字**根本不解释任何事** |
| **「pyocd 走通、烧录校验通过」被当成当前状态** | 那是 2026-10-03 的历史。**现在 pyocd 在本探针上也不通**。引用前先看顶部 2026-10-04 那一节 |
| **`connect_mode` 三种模式全不通**（2026-10-04） | 残留的 openocd 进程独占 USB 接口。见教训第 23 条 |

### 示波器通道归属：CH2 才是时钟（2026-10-02 实测，接线没错）

**探针标注「CH1=clk out、CH2=dio out」是反的。真实对应关系：**

| | 段数 | 段宽 | 判定 |
|---|---|---|---|
| **CH1** | 16 | 9.4 / 18.9 / 37.9 µs —— 全是 9.4 的整数倍 | **SWDIO**（电平保持 1/2/4 个时钟） |
| **CH2** | 364 | 全部 4.6~4.9 µs，高低严格交替 | **SWCLK**（50% 占空比，105.62 kHz） |

第二条独立证据：**CH1 的 14 次跳变全部落在 CH2 的下降沿，偏移 −0.03 µs（14/14）**。
「数据只在时钟下降沿更新」是 SWD 的标准行为，只有数据线会这样。

第三条交叉验证：`--drive 0,1`（SWCLK=0、SWDIO=1）时 CH1=3.30 V、CH2=0.00 V，
与静态段读数**逐位相同**。

**所以：SWCLK↔CH2、SWDIO↔CH1。以后所有读数按这个对应关系走，写下来之前先核一遍。**

这条同时解释掉三个假现象：「两个推挽在对方线上打架出 1.5 V」（其实是探针自己的信号）、
「CH1 全程无时钟、CH2 有 16 根 9.59 µs 等间距脉冲」（**那 16 根就是时钟**）、
以及 ACK 变成 `0b000`。

**教训形态（新增一类）：前 16 条讲「通道没被证明就下结论」，这一条是它的变体 ——
「通道被命名了」不等于「通道被验证过」。命名是人的动作，验证是读数的动作，
两者之间没有因果关系。凡是人告诉你的通道对应关系，一律当作待验证项。**

### 同一条错误，这个项目犯了十七次

**用没验证过的通道/装置/自己的输出下结论。** 它几乎每一次都给出"完全相反"的结论。

1. 把"焊盘旁有无阈值抖动"当成逻辑分析仪探针位置的判据 —— 靠反推位置。
2. 以为核心里 `SWJ_Sequence` 被写坏 —— 与 ARM 上游逐字相同，**差点"修"它**。
3. 用 Horco 的 **v1 HID 接口**扫出"连能工作的探针也失败"，当成重大发现 —— 那个接口是坏的。
4. 自己写的 pyocd 驱动对**两块探针给出完全一样的错误** —— 是 harness 有问题。
5. 把 `count=0x00` 的应答读成"线上读数" —— 那是固件常量。
6. 把「pyocd 报 FAULT」当成"目标认出了帧" —— 那是空实现返回的初值。
7. 把「Horco 在 F103 上可用」当成「Horco 在 H750 上可用」。
8. 把「XRDAP 能用 OpenOCD」当成「XRDAP 能用 pyocd」—— 用户早已记录过 pyocd 驱动它必然 No ACK，我又踩了一次。
9. 在 `mdw` 跑出映射区、OpenOCD 报错闲下来之后抓波形，把静止线当成"探头没接"。
10. 把示波器在 C2（1 V/div）上的读数用 C2（2 V/div）做的标定换算，把 **5.000 V 读成 1.35 V**。
11. 把短接 NRST 到 GND 之后读到的 **1.767 V** 当成"复位已生效"——那是 3.3 V 上拉被高阻短接分压出来的值，高于门限，目标根本没进复位。
12. 把「PA3 松开 + H1.11 短到 GND，PA3 仍读回高」当成"R14 没贴"——中间隔着 100 Ω，推挽输出本来就该赢，**这个测法判不了通断**。用户已经说过硬件都导通，是我没先听。
13. 抓取落在 30 秒保持窗口**之外**，把释放后的 **3.367 V** 当成断路特征——**那是正常值**。同一个数在「释放后」和「没接通」两种情况下完全一样。
14. 把**示波器的空帧**当成"通道里没有波形"（2026-10-02）。`get_waveform_tcp` 结尾发
    `TRMD SINGle`，触发电平又是 0 V，示波器永远等不到触发，绘图区空的，但 CSV 格式完全正常。
    连续据此"证明"了「target 端没有 SWCLK」「H1.7 没有高电平」——**两条都是假的**，
    同一根线万用表一量就是 3.3 V。抓住它靠的是**像素级复核**：把截图转成 PNG 后在绘图区
    逐像素找轨迹颜色，发现之前匹配到的"轨迹"全是底部状态栏的通道图标，绘图区里一条都没有。
    **OCR 读屏幕上的数字不会告诉你这一点**——它照样能读出"3.36 V"这种合理的值。
15. 把 **`0xff` 当成"读输入失败"**（2026-10-02，同一次会话里的连带误判）。在 DIO 被跳线
    短到地的正确接法下测得 `0xff`，当时判成"`INDR` 不看引脚"，还差点去改 `GPIO_Mode_IPU`
    的编码。真相是**测点当时没接在 H1.9 上**；接对之后同一固件读出 `0x00`，
    `--dp-loop` 在同一条件下读出 `0b000`。SDK 里 `GPIO_Mode_IPU = 0x48`、低四位 `0x8` 本来就对。
    **同一个数在两种状态下相同时，它不携带信息**（第 13 条那条规矩的又一次）。
17. **拿「我方更差」的指标当成原因，没先量参照物**（2026-10-02）。本探针 SWCLK 下冲
    −1.10 V（超出 3.3 V 器件绝对最小额定），机制也说得通（ESD 箝位二极管导通 ->
    VSS 弹跳），据此改了压摆率。**而能读出 IDCODE 的 XRDAP 下冲是 −1.800 V。**
    而且目标拔出去时本探针照样下冲 −0.93 ~ −1.03 V。方向反了。
    **规矩：任何「我方比参照物差」的指标，先确认参照物的那个数是多少，
    再谈原因。本项目有过 17 次同类错误 —— 这一次连参照物的 CSV 都在仓库里。**
16. **采信了人给的通道标注**（2026-10-02）。标注写「CH1=clk、CH2=dio」，实际是
    **CH2=clk、CH1=dio**。据此连下两次结论，方向完全相反：先说「两个推挽在对方线上
    打架、分压中点 1.5 V」，后说「接反已确认，故障结案」。真实情况是**接线一直是对的**，
    两个通道都正常。抓住它靠的是**段宽分布 + 跳变是否落在时钟沿**这两条电学判据，
    都不需要相信任何人的说法。
    **「通道被命名了」不等于「通道被验证过」—— 人告诉你的对应关系一律当待验证项。**

### 单路驱动是唯一能判接线的方法（2026-10-02）

判「哪根线是哪根」时，`--drive 1,1` 和 `--drive 0,0` **都没有分辨力** ——
两根都驱高时，两路都读 3.3 V；换一种接法也还是 3.3 V。**两种接法给出同一个数，
这个读数排除不了任何东西。**

必须用**单路驱动**：

| 指令 | 含义 |
|---|---|
| `--drive 1,0` | 只驱 SWCLK，SWDIO 释放（弱上拉 → 3.3 V） |
| `--drive 0,1` | 只驱 SWDIO，SWCLK 释放 |

两根线的静态电平因此完全不同，**任何交叉接线都藏不住**。
本项目 2026-10-02 靠这条一次就把对应关系定死，同一天用双路驱动下的结论全错。

### 判决基准恢复：XRDAP 在同一套线上读到 0x6BA02477（2026-10-02）

仓库 `firmware/tools/samples/` 里存着 XRDAP 在**同一套线、同一颗 H750、同样 100 kHz** 下的波形。
用 `firmware/tools/swd_decode.py` 解出来：

```
46 个时钟 · 请求帧 10100101 · 周转=1 · ACK=100 -> 0b001 (ACK_OK)
数据 32 位 = 0x6BA02477   读回奇偶位=1（popcount 15，一致）
```

**`0x6BA02477` 就是 STM32H750 的 DPIDR，奇偶自洽 —— 目标真的应答了。**
文件名里的 `UNVERIFIED` 只是当初存下时的标注（本轮已用段宽分布重判通道归属，成立）。

**这一条让下面这张对照表成立 —— 它是本项目第一次真正有分辨力的探针间对照：**

| | 本探针 | XRDAP |
|---|---|---|
| 请求帧 | `10100101` | `10100101` |
| 时钟数 / 占空比 | 46 / 50% | 46 / 50% |
| 数据跳变相对时钟沿 | 中位 −0.031 µs，全部 ±0.062 µs 内 | 中位 +0.010 µs，散布 ±72 µs |
| **应答窗口内 SWDIO 被拉低** | **0 / 1371 样本 = 0.0%** | **449 / 894 = 50.2%** |
| ACK / 数据 | `111` / 全 1 | `001` / `0x6BA02477` |

**唯一有分辨力的观察：目标在我们的探针上一次都没有接管过总线。**

已逐条排除（每条都有对照）：接反、请求相位未使能、请求帧内容、时钟频率与占空比、
数据跳变相位、复位与请求之间的空隙（已改成连续一条 118 时钟）、复位前的 SWCLK 空闲电平、
周转时钟数与数据相位（修复后重跑 `--turnaround-scan` 1..4 × 相位）、只发一次传输。

**唯一还没排除的**：探针在周转期间是否真的把 SWDIO 变成高阻输入。
**这一条已于 2026-10-02 用固件自证排除**，见下一节。

## 判决基准在当前台面状态下恢复（2026-10-02，最终状态）

**换上 XRDAP，同一套线、同一颗 H750，立刻读出 `0x20036450`：**

```
openocd -s /usr/share/openocd/scripts -f interface/cmsis-dap.cfg \
  -c "transport select swd" -f target/stm32h7x.cfg -c "adapter speed 100" \
  -c "init" -c "mrw 0x5C001000" -c "shutdown"

Info : Using CMSIS-DAPv2 interface with VID:PID=0x0d28:0x2040, serial=XRUSB-DEMO-...
Info : CMSIS-DAP: SW Version = 2.0.0
Info : SWCLK/TCK = 0 SWDIO/TMS = 1 TDI = 0 TDO = 0 nTRST = 0 nRESET = 0
Info : SWD DPIDR 0x6ba02477
Info : [stm32h7x.cpu0] Cortex-M7 r1p1 processor detected
0x20036450
```

**这条比仓库里那份存档波形更强：存档是「曾经可以」，这条是「现在就可以」。**
基准在当前台面状态下成立 —— 本节之前所有「台面可能漂移了」的保留意见全部撤销。

### 硬件侧全部结案

| 曾被怀疑的 | 状态 |
|---|---|
| SWCLK/SWDIO 接反 | **排除**（单路驱动判决；且实测接线正确） |
| H1 排母短路 | **排除**（反复检测无问题） |
| 目标供电 | **排除**（反复检测无问题） |
| 焊盘接触 / 线缆 | **排除**（反复检测无问题） |
| 目标未进调试状态 | **排除**（XRDAP 同时读到 DPIDR 与 CPUID） |
| 台面漂移 | **排除**（基准当场恢复） |
| SWCLK 过冲压坏输入 | **作废**（XRDAP 的下冲更大：−1.800 V vs 我们的 −0.933~−1.133 V） |
| SWCLK 空闲电平 / 突发首沿方向 | **排除**（基准恢复后重测：两台都在传送前停在低、首沿都是上升沿） |

**结论：故障在本探针固件侧。** 探针发的东西与能工作的探针逐位相同、
探针侧的引脚状态与电气能力也已逐条核实，但目标一次都不接管总线 —— 
所以要找的差异必须在**线上还没被验证过的那一段**。

## 「释放没生效」这条线索已作废（2026-10-02，参照脚对照实验）

### 假设是什么

`--pin-diag edge` 测到：**探针「释放」SWDIO 之后，那条线在 ≤5 ns 内升到 3.3 V。**
而「40 kΩ 内部上拉 + 20 pF 线容」的上升沿应该是 0.8 µs。**5 ns 是推挽的速度。**

三个事实凑在一起像个矛盾：CFG nibble 读回 `0x8`（引脚配置说它已释放）、
释放后上升沿 ≤5 ns（电气上像有人强驱动）、能干净驱动到 0.00 V（目标没在顶我们）。
**如果引脚其实还在推挽输出，目标的 ACK 就永远被顶住读成 `111` —— 能解释全部观测。**

### 判据设计

加一根**参照脚 PA9 → R6(100 Ω) → H1.2**，运行固件从不碰它。
`ref_release()` 与 `PIN_SWDIO_OUT_DISABLE()` **完全同构**（先 BSHR 把 ODR 置 1 选上拉，
再把 CFG nibble 写成 `0x8`），同一块板、同一台示波器、同一个方法、同一根探头，
**唯一变量是引脚**。厂商命令 0x06/0x07/0x08/0x09/0x0A，工具 `--pin-diag ref-*`。

### 实测

`firmware/tools/samples/ref_pa9_rise_200us.txt`：PA9 从 0.067 V 到 3.3 V **约 45 ns 完成**
（受 12.2 ns 采样步长限制，只能说「几十 ns」，绝不是 800 ns）。
**H1.2 上什么都没接，所以这个上升沿纯粹是 MCU 内部上拉产生的。**

### 结论：假设被推翻

**CH32V208 的内部上拉是低阻的，不是 40 kΩ。**
SWDIO 与 PA9 在完全同构的条件下表现一致 —— **两者都正常**，
「释放没生效」这条线索**作废**。

顺带解释掉先前那个推算：「读数比 1.000 → 线路上另有 ≤10 kΩ 上拉」——
**内部上拉本身就在这个量级**，不需要假设目标板上有额外上拉电阻。

**而且它反过来说明：目标要拉低 SWDIO 只有 ~1 mA 的电流要争，毫无障碍。**
上拉压不住目标，这条路彻底关掉。

**教训形态（第 18 次，同第 17 次的形状）：** 我那条推理的每一步都自洽
（40 kΩ × 20 pF = 0.8 µs，5 ns 不可能），**但「40 kΩ」是我以为的，不是测的**。
机制讲得通 ≠ 机制成立。**判据必须能在两种结论之间分开，而不是只支持其中一种。**

---

## 通道归属必须用「跳变」判，不能用静态电平（2026-10-02）

静态电平在多种状态下是同一个数（教训第 13 条）。这一轮又撞上：

CH1 读 0 V、`ref-read` 说 PA9 是高 —— **两个数矛盾**。用固件指令切开：

| | SWDIO 硬驱高 | SWDIO 硬驱低 | 中位电平变化 |
|---|---|---|---|
| **C1** | 3.300 V | 3.300 V | +0.000 V |
| **C2** | 3.333 V | 0.000 V | **−3.333 V** |

**跟着固件指令跳变的那一路就是物理上接在那儿的。** 这个判据不依赖标注、不依赖颜色、
不依赖屏幕截图，也不需要用户报告。**C1 = H1.2/PA9，C2 = 目标侧 SWDIO。**

**这一帧顺带证明 R6 是贴的**：PA9 的内部上拉只能经 R6 才能到 H1.2，
R6 没贴的话 H1.2 会被探头 1 MΩ 拉到 0 V。

**这一轮我错在哪：** 用户报告「H1.2 是 3.3 V」，我先不接受，理由是 CSV 读到 0 V。
后来查明**那帧根本没采集**（SINGLE 等一个 PA9 上不来的上升沿，永远不触发，
CSV 照样返回格式完整的数据）—— **教训第 14 条，原样再犯**。
用户报的是对的，我的读数是旧的。**先怀疑自己的通道，再怀疑别人。**

---

## 厂商命令的 `request` 指向命令 ID 本身（2026-10-02，已修 `bf8f72b`）

`DAP_ProcessCommand` 把厂商命令**原样**转交，`request[0] == 0x80`。
handler 里 `sub = request[1]`，所以布局是：

```
[0]=命令ID(0x80)  [1]=子命令  [2]=保持低字节  [3]=保持高字节
```

保持时间原先读成 `request[0] | (request[1] << 8)` = `0x80 | (子命令 << 8)`：

| 发的包 | 实际保持 |
|---|---|
| `80 05 <lo> <hi>`（edge） | `0x80|(0x05<<8)` = **1408 µs** |
| `80 08 32 00`（ref-edge，请求 50 µs） | `0x80|(0x08<<8)` = **2176 µs** |

**现象：示波器窗口里只有下降沿，一次上升沿都没有**，而命令发完立刻读寄存器
`CFG nibble = 0x8 / 电平高 / OUTDR=1`（固件明明释放了）。保持 2.18 ms，1 ms 窗装不下。

**两条推论：**

1. **要测「释放后的上升沿」，触发必须打在上升沿本身**，不能打在下降沿再去等。
   触发打在上升沿时，窗口必然罩住它，**保持时间多长都不影响结果** ——
   这也是先前那条「SWDIO 释放后 ≤5 ns」的测量**仍然有效**的原因。
2. **驱动低 → 释放这个序列里，上升沿的位置由固件内部的延时决定，不可靠。**
   别指望能用「保持时间」把上升沿摆到窗口的某个位置。

---

### 已经量过、确认相同（探针 vs 参考）

| 项目 | 本探针 | XRDAP |
|---|---|---|
| 请求帧 | `10100101` | `10100101` |
| 时钟数 / 占空比 / 频率 | 46 / 50% / 105.6 kHz | 46 / 50% / 159 kHz |
| 传送前 SWCLK 空闲电平 | 低 | 低 |
| 突发首沿方向 | 上升沿 | 上升沿 |
| 线复位形状 | 51 高 → 16 低 → 51 高 | — |
| 引脚释放（寄存器 + 电气） | CFG nibble 0x8，能驱动全摆幅 | — |
| 下冲 | 更大 | **−1.800 V（更大）** |

### ~~线上尚未验证的（下一步该往这里找）~~ —— 2026-10-03 已全部作废

1. ~~**周转期间 SWDIO 释放的确切时刻**~~ —— **已答**。见「ACK 窗口的逐时钟电平」：
   11/11 传送里 park 之后 SWDIO 最低 ≥ 2.83 V，**目标从未接管**。
   所以「目标能不能在下一个上升沿接管」这个问题在本探针上没有答案可找 ——
   **不是没找到，是这个时刻不存在。**
2. **`turnaround` 的语义** —— 本实现用 1 个时钟；XRDAP 线上也是 1 个。
   ~~但它是在什么电平状态下发的没测过~~ —— **已答**：
   我们的周转位实测 2.900~3.633 V（释放态高电平），两台周转数都是 1。
3. ~~**请求相位第 8 位（park）之后到周转之间的引脚状态**~~ —— **已答**。
   park 沿实测 2.867~3.433 V，从 park 起全程再未回到低位。
4. ~~**目标在总线上有没有留下任何痕迹**~~ —— **已答，而且答案是「完全没有」**。
   ACK 窗口最低电平 11/11 ≥ 2.83 V。

**所以「线上尚未验证」这一节整体作废。剩下的真问题不是「目标什么时候接管」，
而是「为什么目标不接管」—— 见顶部「现状总览」。**

## 当前台面下的逐位对拍（2026-10-02，两台都重新抓过）

两份命名存档，同一套命令、同一个测量点、同一时基（100 µs/div）解出：

| | **XRDAP（能工作）** | **本探针** |
|---|---|---|
| 时钟数 | 46 | 46 |
| 请求帧 | `10111101`（DP 读 RDBUFF） | `10100101`（DP 读 DPIDR） |
| 帧结构合法性 | start=1 stop=0 park=1 parity 奇 | 同 |
| 周转 | 1 | 1 |
| **ACK** | **`100` = 0b001 = ACK_OK** | **`111` = 0b111** |
| 数据 32 位 | 目标驱动 | `0xFFFFFFFF`（全是探针自己的上拉） |

**请求帧不同只是因为两者发的命令不同**（OpenOCD 的读序列 vs 我们的 posted read），
两者本身都合法。**唯一的差异在 ACK 和随后的数据。**

存档：`firmware/tools/samples/xrdap_transfer_100khz.txt`、
`firmware/tools/samples/self_probe_100khz.txt`，同一脚本 `firmware/tools/swd_bits.py` 产出。

**抓取时踩到的三件事（已写进技能 `swd-waveform-capture`）：**

1. **CSV 导出只有窗口的一小段。** 10 ms/div 时截图能看到 0~80 ms，CSV 只有 40~50 ms。
2. **导出是 min/max 包络、每桶两行**（时间差分布实测 `{1ns:3039, 499ns:2919, ...}`）。
   **直接在原始行上做边沿检测，一次跳变会被数成两次。**
3. **不能用「段宽众数」估周期** —— 50% 方波高低半宽不等，众数落在**半周期**上
   （实测 3.03 µs 而真实周期 6.14 µs）。**要用上升沿间隔的众数。**

**还有一个抓取上的坑**：本探针每轮是「线复位 118 个时钟」和「传送 46 个时钟」
两条独立 USB 包，中间隔 ~1.9 ms，100 µs/div 的窗口装不下两者，
触发连抓几次都落在复位上。加了 `--no-reset` 把传送单独罩进窗口
（复位本身已单独核对过：51高/16低/51高，线上实测）。

## 采样时刻扫描：全 111，这条线索也关掉了（2026-10-03）

### 为什么做这个实验

`SW_READ_BIT()` 在 `PIN_SWCLK_CLR()` 之后**零延时**读 `INDR`。而目标在下降沿之后
约 **30 ns** 才把数据放上 SWDIO（目标引脚本体实测，14/14 次跳变偏移 −0.03 µs）。
**当前采样点比数据有效早 25~30 ns，是明确的建立时间违规。**

历史上试过两个极端，都失败：

| 版本 | 采样点 | 结果 |
|---|---|---|
| `963c44a` 之前 | 下降沿后整整一个 `PIN_DELAY()`（≈4.76 µs） | 全 `0b111` |
| `963c44a` 至今 | 下降沿后零延时（≈5 ns） | 全 `0b111` |

**中间的窗口（30 ns ~ 4.76 µs）从来没试过。**

### 做法：做成运行时可扫，而不是刷六次机

`SWDIO_SAMPLE_OFFSET`（`SW_DP.c` 里的全局，寄存器计数 NOP 循环，每迭代 3~4 个 CPU 周期
@96 MHz ≈ 31~42 ns），厂商命令 `0x0B` 设 / `0x0C` 读，主机侧
`dap_probe.py --sample-scan`。

生成代码已在 ELF 里核对：`SWCLK 的 BCR 写 → 从 0x200009c4 载入偏移 → bnez 进循环
→ 读 GPIOx_INDR 偏移 15`。

**第一版把计数器声明成 `volatile` 局部，编译器每次迭代都重新 load/store 栈槽，
一次迭代 ~10 个周期，粒度太粗**；改成先读进普通局部变量后，循环纯寄存器
（`addi / nop / j / bnez`，4 条指令）。

### 参数确实进了时序（自证）

`--sample-scan 0` 20 轮墙钟 **0.35 秒**，`--sample-scan 65535` 20 轮 **0.63 秒**。
偏移 65535 每次采样要等 ~2.3 ms，20 轮 3 个 ACK 采样点共 ~0.12 s 量级 ——
**墙钟差异证明偏移真的改变了采样时刻**，不是「设了个参数没人用」。

### 结果

| 偏移 | 覆盖的采样时刻 | ACK（每格 20 轮） |
|---|---|---|
| 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 | 0 ~ 8960 ns | **全部 `0b111` x20** |
| 3, 4, 5, 6, 7, 8, 9, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48 | 105 ~ 1680 ns（约 35 ns 粒度） | **全部 `0b111` x20** |
| 65535 | ≈2.3 ms（远超半周期） | `0b111` x6 |

**有效的采样窗口是 0 ~ 1.68 µs（半周期 4.76 µs 以内），已经被 35 ns 粒度完整扫过，
一次应答都没有。**

### 结论

**采样时刻不是根因。** 整个半周期内、数据最早有效的 30 ns 之后一直到 1.68 µs，
没有任何一个采样点能让目标应答。

**注意这条结论的分辨力：偏移 0 与偏移 1.68 µs 给出同一个 `0b111`，
但「全区间都 111」和「某个点该有应答而没有」是不同强度的结论** ——
后者依赖「目标在某个采样点会应答」这个前提，而该前提本身
尚未被独立验证（目标在 XRDAP 下的应答窗口是在 ACK 位，不在采样点）。
所以严格说这条排除的是「**采样时刻存在一个能读到应答的窗口**」，
不是「目标应答应被我们读到」。

**剩余未决项收敛到一条：SWDIO 释放 → 目标接管的精确时序。**
（协议层、命令层、请求帧、校验位、时钟、线复位、引脚释放、采样时刻
已全部排除或核实。）

## 采样相位必须先解出来，否则连请求帧都是错的（2026-10-03）

### 现象

在 XRDAP（**能工作**）的存档上，同一帧里解码器给出两种结果：

| 突发 | 请求帧 | 自洽 | ACK |
|---|---|---|---|
| #3 | `11100001` AP 读 offset 0x0 | 是 | `001` |
| #5 | `10111101` DP 读 offset 0xC | 否 | `101` |

**目标行为不会一次采样对、一次采样错，所以这是工具的问题。**

### 判据：请求帧校验位的自洽性

在时钟**上升沿**取样时解出 `ACK=101`；改成在**下降沿之后**取样，ACK 变成 `001`
但请求帧同时从 `11100001` 变成 `11000011` —— **两者不可能同时对**，
说明不是「换个相位就行」，而是原来那个相位本身错了。

真正的判据是**请求帧 parity 与 APnDP/RnW/A2/A3 四位奇偶是否对上**
（`swd_bits.py: solve_phase()`）。实测这个判据**有分辨力**（6.10 µs/周期）：

```
frac 0.05 ~ 0.45   请求 11100001   自洽=是     (9/19 个相位)
frac 0.50 ~ 0.95   请求 11000011   自洽=否
```

**一个干净的转折点**，所以它不是「碰巧有一个相位看着顺眼」。
采用 frac 最小的自洽相位（离上一位数据最远）。

**关键：靠的是「自洽」这个布尔量在相邻相位上取值不同，
而不是靠某一次读数的具体数值。** 一个数在两种状态下相同时不携带信息。

### 解出来的事实

6 个突发**全部**落在同一相位区间，请求帧和 ACK 一起稳定：

| | 值 |
|---|---|
| 请求帧 | `10111101` = DP 读 offset 0xC (RDBUFF)、`11100001` = AP 读 offset 0x0 |
| 周转 | 1 |
| **ACK** | **`001` → bit0=0,bit1=0,bit2=1 → ack = 4 = `DAP_TRANSFER_FAULT`** |
| 数据 | 解出 `0x80808000`，与 OpenOCD 报的 `0x20036450` 不符，**仍未解释** |

**ACK 是 FAULT 而不是 OK**，但这**恰恰证明目标确实应答了** ——
ADIv5 里 FAULT 的定义是「目标认出了帧，但这次访问失败」。
DP 读 offset 0xC（RDBUFF）在没有投递过 DPIDR 读时返回 FAULT 是符合规范的。

**这与我们探针的 `0b111` 是本质区别**：`0b111` 是「那头没东西」的默认值，
目标一次都没接管总线；FAULT 是目标主动应答。

**注意别把它当成「参考探针读不到目标」** —— OpenOCD 反复读到 `0x20036450`，
说明它在重试这个 FAULT。**FAULT 和「没应答」必须分开读**（AGENTS.md 诊断边界一节
早就写过这条，这次又验证了一遍）。

### 顺带记三条

1. **`trmd` 回读不含斜率**：`trigger_select` 给的是 `EDGE,SR,C1,HT,OFF`，
   斜率在 `C1:TRSL?` 里。用 `trigger_select` 判断斜率设没设上会误判。
2. **延迟是相对触发点的偏移**，不是绝对时间。想看 ACK 窗口要用**正**延迟
   把窗口往后推；用负延迟会推到触发点**之前**，而 SWD 活动只存在于突发里，
   于是永远等不到触发（表现为 `acq:Ready` + CSV 0 点的空帧）。
3. **空帧的原因要先查前提**：连续三次把 0 点空帧归因成时基/延迟，
   实际是 **openocd 进程早死了**，日志 2644 行不动了。
   **抓之前先确认流量还在产生。**

## 逐位对拍：两台探针同一相位区间，结论终于有分辨力（2026-10-03）

### 先解决抓取：自持续流量（厂商命令 `0x0D`/`0x0E`/`0x0F`）

| | 值 |
|---|---|
| 单次 `DAP_Transfer` USB 往返 | **16.15 ms** |
| 一次传送在线上 | 436 µs（46 × 9.47 µs） |
| **总线占用率** | **2.7%** |

导出切片只有窗口的一半，所以 5 ms 切片只能罩住约 19% 的周期。
**实测连续三次抓取全都只框到 9 个时钟** —— 那正是 46 个被截断后的样子。

降占用率要改固件的固定开销，**但刷机期间没有流量可抓** —— 死锁。
破法是让固件自己发：主机发一条命令，`DAP_Vendor_Fill_Service()` 在主循环里
**排在 USB 服务之前**一直发传送。开启后 5 ms 切片里出现 5 段连续 92 时钟突发，
周期 9.34 µs = 107.0 kHz，**占用率接近 100%**。

**92 个时钟 = 2 × 46**：一次 `DAP_Transfer` 的两条 op（`0x02` 投递 + `0x0E` 取回）
**都发了**。这与之前用 USB 读到的 `response[1] = 0`（只有第一条）不一致 ——
那条读数是在 ACK 不为 OK 时取的，而自持续流量下固件每轮都重新走完整流程。

**代价（实测）**：`fill-status` 会**超时** —— 主循环被占满，USB 命令排不上队。
所以开启期间**只能用示波器判断，不能靠 USB 查询**。

### 对拍结果

`firmware/tools/samples/self_fresh_2026-10-03.txt`（本探针）
对 `samples/xrdap_fresh_2026-10-03.txt`（XRDAP），同一套 `swd_bits.py`、
同一套相位求解判据：

| | **XRDAP（能工作）** | **本探针** |
|---|---|---|
| 采样相位自洽区间 | frac 0.05~0.45 | **frac 0.05~0.45** ✓ |
| 请求帧 | `10111101` DP 读 offset 0xC | `10100101` DP 读 offset 0x0 |
| 帧结构 | start=1 stop=0 park=1 parity 奇 | **同** |
| 周转 | 1 | **1** ✓ |
| **ACK** | **`001` = `0b100` FAULT** | **`111` = `0b111`** |
| 数据 | 目标驱动（值仍未解释） | `0xFFFFFFFF`（全是自己的上拉） |
| 突发一致性 | 6 段全同 | **5 段全同** |

**这条对拍有分辨力**：同一相位区间、同一判据，参考探针读到 FAULT
（证明目标接管了总线），我们这台读到 `0b111`（目标一次都没动）。

**采样相位这条线索彻底关掉。** 此前「ACK 会不会只是采样点不对才读错」这个可能
已排除 —— 现在用的是和参考探针相同的正确相位，两者却在 ACK 上分歧。

### 剩余未决项（收敛到一条）

**SWDIO 释放 → 目标接管的精确时序。** 在请求帧逐位正确、相位正确、周转相同、
线复位合规、引脚释放已核实（PA9 参照实验）的前提下，
唯一还没量过的是**目标从哪一刻开始接管总线**，而那一段在线上还没有分辨力。

## ACK 窗口的逐时钟电平：目标全程未接管（2026-10-03）

存档 `firmware/tools/samples/self_ack_window_2026-10-03.txt`。
1 ms/div（导出 5 ms，`wavedesc effective_end = 0.005 s`），自持续流量开启，
**11 个完整传送，每段 46 沿，周期 9.343 µs = 107.0 kHz**。

### 传送#0 逐时钟的 SWDIO（取本时钟前 90%，避开与下一时钟重叠）

```
沿#  区间(us)          最低桶   最高桶   含义
  #0  115.471..123.880   -0.800    3.367   start
  #1  124.898..133.307    0.000    4.233   APnDP
  #2  134.429..142.838   -0.800    3.367   RnW
  #3  143.922..152.331   -0.367    0.667   A2
  #4  153.418..161.827    0.000    4.233   A3
  #5  162.824..171.233   -0.800    3.367   parity
  #6  172.209..180.618    0.000    4.200   stop
  #7  181.584..189.993    2.867    3.433   park      <- 从这里开始全是高
  #8  191.095..199.504    2.900    3.633   周转
  #9  200.646..209.055    2.900    3.633   ACK[0]
  #10 210.136..218.545    2.900    3.633   ACK[1]
  #11 219.625..228.034    2.900    3.633   ACK[2]
```

**11 个传送的 ACK 窗口（周转 + 3 个 ACK）最低电平全部 ≥ 2.83 V。**

**判据有分辨力**：同一段数据里，请求相位（沿#0~#6，探针自己驱低）测到
**−0.8 V**，而 ACK 窗口测到 **2.9 V** —— **两个不同状态**，
不是「同一个数在两种情况下相同」。这条符合 AGENTS.md 那条「一个数在两种
状态下相同时不携带信息」的例外情形：这里两个状态给出了不同的数。

### 关于「释放 → 目标接管」这条未决项

**这条其实已经被上面这组数据回答了，只是形式和预想不同。**

原本要找的是「目标从哪一刻开始接管总线」。但既然目标**在 ACK 窗口里从未接管**
（11/11 传送，最低 ≥ 2.83 V），那么「接管时刻」这个问题在本探针上**没有答案可找** ——
不是还没找到，是**根本不存在这个时刻**。

所以剩余未决项要重新表述：**为什么目标不接管？**
而不是「目标什么时候接管」。这个转变很重要 ——
前者要回答「差异在哪」，后者会让人继续去找一个不存在的边沿。

### 顺带记三条抓取上的坑

1. **导出宽度不与时基成正比**：1 ms/div 时导出 5 ms（19949 点），
   但同一次设置下也导出过 5 µs（5000 点，1 ns/点）。**不要靠 CSV 首尾相减
   推断时间跨度，要读 `wavedesc` 的 `effective_end_s` 和 `horiz_interval`。**
2. **时基细于 100 µs/div 时导出退化**：200 ns/div 导出 2 ns，1 µs/div 导出 10 ns，
   而时钟周期是 9348 ns —— **一个周期都装不下**。所以「看清 ACK 边沿」这条路
   在这台仪器上走不通，判据必须改成粗时基 + 统计量。
3. **CSV 首列是秒**，`load_raw` 已乘 `1e6` 换成微秒。手写分析脚本时
   又乘了一次 `1e9`，导致把 5000 µs 看成 5000 ns，进而把 516 个噪声翻转
   当成时钟沿。**单位错一次，后面所有统计都错。**

### SWDIO 引脚自证：探针侧彻底核实无误（2026-10-02）

从外面量不出「释放态」：释放态和推挽态的电平**都是 3.3 V**。能分开的是**边沿**
（推挽 ns 级，40 kΩ 上拉 + 10 MΩ 探头约 0.8 µs），而 `SWJ_Sequence`（`SW_DP.c:90`）
只有 SET/CLR，**固件里没有任何路径能让引脚停在释放态足够久**。
所以加了厂商命令 `0x80` 让固件自己造那条沿，并把 CFG 寄存器读回来。

**三个测量结果：**

| 测量 | 结果 | 含义 |
|---|---|---|
| 寄存器 | 释放后 CFG nibble = **0x8**（输入 + 上拉），OUTDR = 1，SWCLK nibble 仍 0x3 | **释放确实发生** |
| 电气 A/B（同设置同通道） | 释放态 3.3333 V vs 推挽高 3.3333 V，**差值 +0.0000 V** | 拉住线的**不是**探针的 40 kΩ 内部上拉（那会读 3.173 V，差 5 个 33 mV 量化步） |
| 可控性 | `--pin-diag edge` 能把线稳定压到 **0.00 V** 保持 200 µs | 引脚可控，且**目标没有在对抗我们** |

**推算**：读数比 = 1.000 → 分压比 ≥ 0.99 → 线路上另有 **≤ 10 kΩ** 的上拉
（最可能是目标板上的 SWDIO 上拉电阻）。**≤ 10 kΩ 意味着目标拉低它毫无困难 ——
所以弱上拉不是故障原因。**

上升沿实测「≤ 269 ns」（5 Mpts 抽取，桶宽 ≈269 ns）。注意这条**只能说 ≤ 269 ns**，
先前一度写成「≤ 20 ns」是下结论太快。

**探针侧到此每一条都有测量、没有推理：**

| 项目 | 实测 |
|---|---|
| 请求帧 | `10100101`，与 `SW_DP.c:181-197` 编码逐位一致，与 XRDAP 相同 |
| 时钟 | 105.62 kHz、50% 占空比，数据跳变相对时钟沿 ±0.062 µs |
| 线复位 | 连续一条 118 时钟，51 高 → 16 低 → 51 高 |
| 周转 | 1 个时钟，释放时机正确 |
| 释放 | CFG nibble 0x8 + OUTDR=1 |
| 输出能力 | 干净驱动 0.00 V / 3.33 V 全摆幅 |
| 上拉通路 | ≤ 10 kΩ |

**而目标在应答窗口里一次都没有接管总线**（SWDIO 被拉低 0/1371 样本，
XRDAP 参考 449/894）。探针这一侧已无可观测疑点。

**基准已在当前台面状态下恢复**（XRDAP 当场读出 `0x20036450`，
见「判决基准在当前台面状态下恢复」一节）。硬件侧全部结案，**故障在固件侧**。

工具：`--pin-diag {release,read,restore,drive-high,drive-low,edge}`、`--pin-edge-us`。

### ~~SWCLK 过冲（−1.10 V）压坏目标输入~~ —— 作废（2026-10-02，假设方向反了）

曾提出的假设：本探针 SWCLK 下冲到 **−1.10 V**，超出 3.3 V 器件 I/O 绝对最小额定
（典型 −0.3 V），目标 ESD 箝位二极管导通、电流灌进 VSS 造成轨电压弹跳，
使调试口无法应答。据此把 `DAP_SWD_SLEW_BITS` 从 50 MHz 改成 10 MHz。**已回退。**

**两条反证，都来自 CSV：**

| | 下冲最低 | 那次读的结果 |
|---|---|---|
| **XRDAP（能工作）** | **−1.800 V**（SWDIO，就在解出 `ACK=001 / 0x6BA02477` 的那个突发里） | 读出 IDCODE |
| 本探针 | −0.933 ~ −1.133 V | `0b111` |

**下冲更大的那台在工作，下冲更小的那台不工作。**

第二点更直接：**目标拔出去时（线那头什么都没接），本探针的 SWCLK 照样下冲
−0.933 ~ −1.033 V**（`user_cap_C1.csv`、`dp5_C1.csv`）。目标根本不在回路里，
这个过冲不可能影响它。

另外 R10=100 Ω + 线容在 ζ = Rₛ/(2·Z₀) ≈ 1 上是**临界阻尼**，
`ring_C1.csv` 里也只有一个极小值 + 单调恢复、没有符号交替 —— 那是探头耦合
（10× 探头输入电容 ~12 pF 与地夹引线电感），不是线上振铃。

**教训形态（第 17 次）**：拿一个**在本方**、看起来严重、且**机制说得通**的读数下结论，
却没有先问「能工作的那台是不是更严重」。
**任何「我方更差」的指标，在当成原因之前，必须先量一遍已知能工作的参照物。**

### `swd_decode.py` 的采样窗口缺陷（2026-10-02 已修）

原来取样是「前后各 5 个样本取多数」。在 105 kHz / 249 ns 每点的导出下，
那等于 **±1.25 µs，接近位周期 9.47 µs 的 1/4**，会把边沿附近的样本混进来。

**后果**：同一帧曾被解成 `10111100`（park 位异常），当成待判读的固件疑点记进了档案。
修好窗口后重解是 **`10100101`**（park=1，正确）—— **那个「异常」是我自己的工具造的。**

已改为**按时间窗口**取样（默认 ±0.3 µs，与采样率无关），并补上：
两路都没有方波特征时**直接退出、不猜**（之前会把「一路全平」的那路当成时钟）。

### 基准失效有两种，形状相同（2026-10-03 新增，第 19 次）

**这一轮我看到 XRDAP 也读不到目标，一度判定「基准失效」，还写进了提交说明。**
实际原因是 **SWD 线还留在本板** —— 用户指出「一次只能连接一个」。

**两种情况的读数一模一样（都是 `0b111`），但结论相反：**

| 真实原因 | 含义 | 该做什么 |
|---|---|---|
| 线接错了探针 | 基准**没失效**，是我的读数对象错了 | 换回正确的探针 |
| 真的失效 | 一切基于对照的结论作废 | 修台面 |

**我判成了后者。** 触发我的推理是「三块不同的软件通路（openocd 1 MHz、
openocd 100 kHz、pyocd 直连命令）都失败，所以不是软件问题」——
**这条推理本身成立，但它只排除了「软件通路」，没有排除「线接在哪」**。
三种通路用的是同一根线，线接错的话**当然一起失败**。

**这是教训第 13、17 条的一个新变种：把「同一手段的不同参数」当成多次独立验证。**
真正的独立变量是**换了物理通路**（USB 驱动层、协议实现、时钟频率），
**不是线在哪** —— 后者是所有通路的**共同前提**，前提错了，所有通路必然一致失败。

**判据：至少要有一条通路的差异是「物理接入」而不是「软件参数」。**

### 三个工具自身的坑，同一晚连续踩中（2026-10-03）

| 坑 | 现象 | 代价 |
|---|---|---|
| 单位错一次 | CSV 首列是秒，`load_raw` 已乘 `1e6`；手写脚本又乘 `1e9`，5000 µs 看成 5000 ns | 516 个噪声翻转被当成时钟沿，整轮统计作废 |
| 导出不与时基成正比 | 1 ms/div 导出过 5 ms（19949 点），也导出过 5 µs（5000 点） | 靠首尾相减推断时间跨度，两次结论互相矛盾 |
| 空帧先怀疑前提 | 连续三次把 0 点空帧归因成时基/延迟，实际是 openocd 早死了 | 绕了三轮才回到「先确认流量还在产生」 |

**共同形态：我拿到的数不对时，第一反应是「设置不对」，而不是「我读错」。**
第 14 条已经记过一次，这次是同一形状的变种。

### 先对齐时间轴，再解读读数

第 13 次错误暴露出一条独立于通道验证的规矩，单独列出来：

> **任何"某个状态持续了多久"的实验，抓取必须落在那个窗口内，而且要能证明自己落在窗口内。**

判据是**让窗口远长于抓取耗时**（120 秒保持 + 5 秒内抓完），而不是靠"我 sleep 了 5 秒所以应该在里面"。
`--connect-under-reset` 那种每轮只有几十毫秒的循环，配任何带重试的抓取都必然踩空。

**一个数在两种状态下相同时，它不携带信息**——和 `0b111` 一样。3.367 V 既是"释放后的正常高电平"
也是"没接通"，所以只看这一个数无法区分。

### 判决基准自己也会失效，而且不报错（2026-10-02）

本项目判定"故障在探针侧"的**唯一依据**是：同一时刻、同一套线，XRDAP 读出 H750
（`0x6ba02477`），本探针全 `0b111`。

**2026-10-02 这条基准自己失效了**：XRDAP 也读不到了。

```text
C3 电源：  3.358 V     target 有电
C1 SWCLK： 3.23 V 恒定  零跳变
C2 SWDIO： 3.28 V 恒定
XRDAP：   0b111 ×（1 MHz / 100 kHz 都一样）
```

**这不代表本探针好了，而是对照失效了。** 没有可信参照，本探针和任何一块探针之间的波形差异
都无法归因。

要点：

1. **基准失效和"故障消失"在读数上完全一样**，都是 `0b111`。区分不了，就不能宣布收工。
2. **在基准恢复之前，不要继续做波形对比实验**，也**不要把"硬件已排除"写进结论**。
   SWD 读目标这一条应保持"**未判决**"，而不是"已定位在探针侧"。
3. 这条会话里 target 被反复插拔、CLK/DIO 互换过、示波器探头夹在芯片引脚上，中间还有一段时间
   target 断开。**基准是在某个具体台面状态下拿到的，那个状态本身会漂移。**
4. 恢复基准的判据只有一条：**`ref_probe.py` 在 XRDAP 上读出 `0x6ba02477`**。
**（这条已于 2026-10-02 达成，见「判决基准在当前台面状态下恢复」一节。）**
   在此之前，SWD 相关的任何读数都只能当作无参照的孤立数字。

### 由此得到的五条硬规矩

1. **每引入一个新通道（新仪器、新接口、新探针、新测试脚本），先证明它能给出正确结果，再用它下结论。**
   正例：`ref_probe.py` 在 Horco 上读出 `0x1BA01477`；OpenOCD 在 XRDAP 上读出 `0x20036450`。
   反例：Horco 的坏 HID 接口、坏掉的 FX2 掉线、pyocd 驱动 XRDAP、我自己的 harness。
2. **硬件排查尤其危险**：一台不稳定的仪器不会报错，它会安静地给出错误数字。
3. **物理状态会在会话中途静默改变，让旧测量作废。** 2026-10-01 三次：接线被扰动、
   短接没实、探针插回去改变了驱动源数量。**每轮开测前先用一条命令确认基线还成立**
   （本项目是 XRDAP 的 `mrw 0x5C001000` 回 `0x20036450`），不成立就先修台面，别急着解读新数据。
4. **一条讲得通的机制不等于机制。** 采样点那个假设每一环都自洽，测出来是错的。
   写进提交记录的假设必须标明"已测/未测"，被推翻时要留下推翻它的那次测量。
5. **判决基准会静默失效，失效时读数和"故障消失"一模一样。** 见上面那一节。
   **基准没恢复之前，不做对比实验，也不把结论从"未判决"升级成"已定位"。**

## 示波器 / 仪器使用（2026-09-30 新增，替代 FX2 LA）

SDS824X HD 走 **LAN TCP 5025** 裸 SCPI，绕开 USB 闪断。用 `siglent-sds-mcp`
（`~/opt/siglent-sds-mcp`，注册名 `siglent-sds`）驱动，20 个工具。

**读数规矩（每条都因为违反过它而误判过）：**

- **绝对电压只能信固件内置标尺。** `siglent-sds-mcp` 的 CSV 电压在面板 offset 非零时会差一个
  常数（实测 C1 offset=1.02 V 时偏 −2.31 V，offset=0 时准确）。**换算前一律先做一次标定**：
  `dap_probe.py --burst --burst-data zeros` 给出 0 V、`ones` 给出 3.3 V，
  两次同设置采集就得到当次的换算。面板一改就必须重标，硬编码常数一定失效。
- **`MEAN` / `MIN` / `MAX` 在突发信号上会自相矛盾**，只有 `PKPK` 和波形数据可信。
  实测过一次 `MEAN=0.12 V` 而信号明明是 0↔3.3 V 方波。`MIN`/`MAX` 会被 min/max 抽取漏掉
  短脉冲。用波形数据算平台，别用统计项。
- **`STOP` 之后不要发 `WFSU`**，会刷掉刚停下那一帧，SWD 这种一次性突发直接丢失。
- **`get_waveform_tcp` 每次结束会发 `TRMD SINGle`，把示波器留在等待触发状态（2026-10-02 栽过）。**
  配合被清成 `0 V` 的触发电平（`C2:TRLV?` 回 `0.00E+00`），示波器**永远等不到触发**，
  绘图区里一条波形都没有，而 `WF? DAT2` 照样回**格式完全正常的 CSV**（几万个点、min/max
  都在 ±0.3 V 附近）。它不报错，只是安静地返回"看起来像数据"的零电平。
  - 设触发模式要用 `configure_acquisition_tcp({command:"auto"})`。**`command:"run"` 只发 `ARM`，
    不改模式**——之前一直用它，模式其实还是 SINGLE，这就是连续多次抓不到波形的原因。
  - 读波形时传 `restore_trmd:false`，并在每轮采集前重新设一次 `auto`。
  - 抓完立刻用 `TRMD?` 确认回的是 `AUTO`。
  - **判"这帧到底有没有波形"不能只看 CSV 有没有点**，要看点数是否与之前同设置一致：
    正常 200 µs/div 是 3 万～6 万点，返回 0 点是空帧。
- **窗口要够大。** 请求相位只有 8 个时钟（100 kHz 下 76 µs），200 µs/div 的窗口很容易整段错过；
  抓请求字节用 2 ms/div（20 ms 窗口）。
- **`horizontal` 间隔取 `WF? DESC` 的 `HORIZ_INTERVAL`**，别用面板时基或 `:SARA?`，
  错了会静默算错。
- **拆线对照**：测完把线从目标上拔掉再测一次。读数若完全一样，说明这次测量没有分辨力。

**`ref_probe.py` 修过的 bug（会让所有对照结论失效）：** `DAP_Connect` 传了 `0x00`（JTAG 端口），
应为 `0x01`（SWD）。传 0 时 `PORT_SWD_SETUP()` 不执行，SWD 引脚停在复位态输入上，
但探针在 USB 上应答完全正常、`DAP_Transfer` 也回长度正确的应答 —— **ACK 恒 `0b111`**。
和「没接探针」完全无法区分。

**厂商 WCH-DAPLink 固件（`固件/V208_IAP_APP.bin`）不能用作本板 SWD 对照**：
它驱动 **PA13/PA14**，而本板 PA13 是 `DI`（WS2812 数据线，实测接 PA2）、PA14 在网表里
不出现，与 R10/R12 无关。刷进去后 H1.7/H1.9 上一点波形都没有，示波器实测确认。
（此前记录的「厂商固件引脚同为 PB13/PB15」是错的，已作废。）

## 固件现状

**2026-10-03 更新：SWD 读目标已打通，pyocd 烧录 H750 成功并校验通过。**
LED / WS2812 灯效、触摸、CMSIS-DAP 命令层、USB HID、pyocd 兼容性全部可用。
烧录命令见顶部「一句话结论」。

~~除 SWD 读目标之外全部正常：LED / WS2812 灯效、触摸、CMSIS-DAP 命令层、USB HID、
pyocd 兼容性都可用。**SWD 读目标这一条是未解决故障**，不影响其余功能。~~

**2026-10-02：这条故障的定位状态退回到「未判决」。** 此前依据的判决基准
（XRDAP 同时刻读出 `0x6ba02477`）已经失效——XRDAP 现在也回 `0b111`，
所以"故障在探针侧"这个结论**当前没有有效对照支撑**，不要再引用它。
恢复判据见「判决基准自己也会失效」一节。

**同时确认：本探针的 SWDIO 输入读取路径是好的**（2026-10-02 实测）。
DIO 经跳线短到 GND 时，C2 在 PB15 芯片侧读到约 0 V，`--swdio-level` 回 `0x00`，
`--dp-loop 3` 回 `0b000 ×3`；正确接线接回 target 后同一固件回 `0b111 ×10`。
把 CLK/DIO 互换则回 `0b000 ×10`。**探针能真实采到线路电平，不是固定返回值。**

本轮实际交付的修复：

| 提交 | 内容 |
|---|---|
| `6db6ec0` | **真 bug**：`PIN_SWDIO_OUT` 漏 `& 0x1U` 掩码，导致 APnDP 被驱高、每次 DP 读都被当成 AP 读，并毁掉所有内存写。线上实测 `11111101` → `10111101`。这个修复对任何目标都有效 |
| `327171a` | **产品缺陷**：USB 产品字符串 `CH32V20x` → `CMSIS-DAP`，之前所有标准 CMSIS-DAP 主机都认不出本探针 |
| `02f414d` / `5f3c0ae` | `dap_probe.py` 的 IDCODE 读改对（Transfer Count 语义 + DPIDR 只读 + posted read），并修好应答解析 |
| `4d7b52d` / `f8b35e6` / `5542771` | `firmware/tools/ref_probe.py`：换探针读同一套线的判决工具 |

**`6db6ec0` 那个掩码 bug 是这轮唯一改变固件行为的实质修复，但修好之后目标仍不应答。**

## 这块固件的两个协议细节（反汇编确认，别再搞错）

- **`DAP_Transfer` 的 Transfer Count 是字面次数，不是"次数 - 1"。** `DAP.c` 里是
  `while (request_count != 0) { request_count--; ... }`，所以 **`0x00` = 零次传输**。
  机器码上很明确：`packet[2]` 装进 `s3`，`0x2f02` 的 `bnez s3,2f48` 直接跳过整个循环体，
  `response_value` 停在 `0x2ef6` 的 `li a0,0` 初值上，最后被 `0x2f30` 的
  `sb a0,2(s11)` 写进应答的 ACK 字节。
  **所以 count=0x00 报出来的 `00` 是固件常量，不是线上读数。** 我曾经拿这些行当
  "线被拉低"的证据下了一串结论，全是错的——那些测试根本没发过 SWD。
- **读 DPIDR 的请求字节是 `0x0E`，不是 `0x0C`。** `DAP.h:152-155` 定义
  `APnDP=bit0, RnW=bit1, A2=bit2, A3=bit3`，`DAP.h:205-210` 定义
  `DP_ABORT=0x00(只写) / DP_SELECT=0x08(SW只写) / DP_RDBUFF=0x0C(只读)`。
  所以 `A[3:2]=11` 就是偏移 `0x0C`，**只读**；`0x0C` 的 RnW 位是 0，往里写是
  往只读寄存器写。读就是 `0x0E`（RnW=1）。
  读 DPIDR 还必须做 posted read：第一次传输只拿回上一轮留在 RDBUFF 的值，
  第二次才拿到真值，所以要 `05 00 02 0E 0E`（count=0x02 = 两次传输，两个 `0x0E`）。
- **`DAP_Info(0x05)` 回空是正确行为，不是 bug。** `DAP.h:125` 是
  `#define DAP_ID_CAPABILITIES 0xF0U`，而 `0x05` = `DAP_ID_DEVICE_VENDOR`
  （`DAP.h:120`），是字符串 ID，其 getter 在 `DAP_config.h:140-142` 就是个
  返回 0 的桩。`DAP_Info(0xF0)` 正常返回 `0x11`（SWD | AtomicCommands）。
  此前记的"能力位取不到"是**记错了 info ID**，删掉即可。

## 释放路径已逐条验证正确（2026-09-29，反汇编 + DWARF）

`SWD_Transfer` slow 版在 `0x3974`，应答相位的释放序列在 `0x3b9a`–`0x3bb6`：

```
3b9a: sw  a2,-1008(a3)   BSHR  = SWDIO_PIN      先设 ODR=1 选上拉
3ba4: lw  a4,-1020(a3)   读 CFGHR
3ba8: and a4,a4,0x0FFFFFFF                      清掉 PB15 的 nibble
3bb0: lui a2,0x80000    = 0x80000000 = 0x8 << 28   PB15 shift = (15-8)*4 = 28
3bb4: or  a4,a4,a2
3bb6: sw  a4,-1020(a3)   写回 CFGHR = 输入 + 上拉
```

**无条件执行一次**，park bit 之后直落，不在任何条件分支里；`0x3bb6` 到三次
`SW_READ_BIT`（`0x3bfe/0x3c3c/0x3c7e`）之间没有别的 CFGHR 写，turnaround 循环
（`0x3dd8`–`0x3dfc`）只动 SWCLK。三条收尾路径（OK `0x3d40` / WAIT-FAULT `0x3fda` /
协议错误 `0x40f0`）都执行 `PIN_SWDIO_OUT_ENABLE()` 收回推挽并置高，
`CFGHR` 写的都是 `0x30000000 = 0x3 << 28`。**没有一条路径把引脚留在输入态。**

## 诊断边界

> **⚠ 本节混杂了「仍然有效」和「已被后续推翻」的条目。**
> 带 `~~删除线~~` 或标「已作废」的是历史记录，**不要再照着做**。
> 现行的判据见顶部「现状总览」。

- SWD 目标访问的有效 ACK 是 `0b001`；`0b111` 是目标没认出帧，`0b100` (FAULT) 是
  **认出了帧但这次访问失败**。**这两者含义完全不同，排查方向也不同**，
  不要把 `0b100` 也当成"没接上目标"。`0b111` 不能当作 IDCODE 成功。
  **2026-10-03 新增证据**：参考探针在同一套线上读到的是 **FAULT（`0b100`）**，
  说明目标确实应答了；而本探针是 `0b111`，两者可直接区分。
- **空排针上读到 `0b111` 不能证明 SWDIO 通路是通的**：`PIN_SWDIO_OUT_DISABLE()` 打开的是 MCU 自己的弱上拉，所以"线断在引脚之后"读到的完全一样。
  **⚠ 已作废（2026-10-03）**：「弱上拉」这个前提被 **PA9 参照脚实验推翻** ——
  CH32V208 的内部上拉是**低阻**的（上升沿几十 ns，不是 40 kΩ 的 ~0.8 µs）。
  但本条的**结论仍然成立**，只是机制不同：空排针时那条线由内部上拉拉高，
  与"线断在引脚之后"读到的电平逐位相同。
- **区分不了的两件事要说清**：`0b111` 无法区分"没接目标"和"线断在 MCU 引脚之后"（两者都是同一个内部上拉在起作用 —— **注意不是"弱上拉"，见上面那条作废标注**）；`--swdio-level` 的 `0xFF` 只能排除"短到地"。~~真正能判"接通了没有"的是下面的抖动密度法。~~
  **⚠ 抖动密度法已不适用（2026-10-03）**：它依赖 FX2 LA 的 1 MΩ 输入与上拉分压，
  而 SDS824X 的 10 MΩ 输入不加载、毛刺根本不出现（实测目标在 H750 上、
  线已接通、驱动确认在动时，C2 上 SWDIO 在 park 位之后连续 70 个时钟零跳变）。
  **现行判据是 ACK 窗口的逐时钟电平**（见顶部「最硬的一条证据」）。
- `DAP_SWD_Sequence` 请求格式必须包含命令号、序列数量、每个 sequence info 和数据；常见错误是漏掉序列数量字节。
- SWD 波形采集固定使用 CH0=SWCLK、CH1=SWDIO、CH2=RST；目标复位未接出时 CH2 没有有效目标复位波形。
- 判"引脚到焊盘通不通"时**只信"驱高"**：CH0/CH1 接 H1.7/H1.9，固件 `--drive 1,1` 后读到 1 才是通。读到 0 分不清"驱低"和"线没接"，因为仪器自己的上拉/下拉造不出 1 但能造出 0。**注意 CH1 浮空时读数就是 0，和"被驱低"一样**，所以空闲电平完全不携带信息——空排针和接着没电的目标，测到的空闲电平逐位相同。
- **目标不响应时的排查顺序**：先确认目标带电（用 H1.1 的 5V 或 H1.3 的 3V3 供电时，目标的电源灯必须亮），再确认共地，再确认四根线没接反，最后才怀疑固件。协议层无应答的表现是 ACK 恒 `0b111`、读回全 0，与速率（10 kHz~2 MHz 试过）、周转/数据相位配置、读哪个 DP 寄存器都无关。
- ~~**判"目标有没有真的接到 SWD 线上"看 CH1 抖动密度，不要看电平**（**已作废 2026-10-03，见上）**。用 `--idcode-loop 1.6` 抓 4 MHz × 1 s，实测噪声底噪 `112.6 ± 3.2` 次/毫秒（8 次采样，范围 105~116），释放期高电平 `0.9979 ± 0.00006`。目标接上并共地时同一配置实测 **180 次/毫秒**，高出 21σ。
  - `105~116` → 目标对这两根线毫无影响：线没接到目标，或没共地
  - `~180` → 目标确实在这两根线上（有影响），**但不表示它健康**，只表示接通了

  电平和空闲读数都不携带这个信息：CH1 浮空时读数是 0，和被驱低一样；空闲时目标接上与拔掉都是 0.9978。**先测 8 次拿到自己的底噪再判读**——180 这个数一度被我误判成噪声，又被我误判成信号，两次都错在没测方差就下结论。
  **注意这条只能单向用**：`105~116` 说明目标对线没有影响，但接上一个已供电却空闲的目标（其 PA13 是高阻脚，对节点电压无贡献）同样落在这个带里，所以它**不能证明线没接到目标**。
- **`sigrok-cli -O hex` 每个字节装 8 个样本，最早的样本在 bit0**，按字节逐个当布尔读会得到
  `15`、`240`、`62` 这种值，看着像仪器坏了。100 kHz 方波配 1 MHz 采样就是 5 高 5 低，
  正确解出来是 `0x0F` / `0xF0` 交替 —— 数据一直是对的，是读法错了。写解码器前先拿一段
  已知波形校一遍解包。
- **主机驱动的 SWD 流量，触发脚本必须先于采集启动。** 这台 FX2 LA 采 `250000` 样本（1 MHz
  下 250 ms）就结束，采集窗口远短于 `swd_trigger.py` 跑一轮的间隔；顺序反了会拿到一段全平的
  空闲信号，看起来完全像板子没发。`SWD_SELFTEST.md` 里「先启动 sigrok-cli」只对**自检固件**
  成立（那种镜像从复位起就自己发），主机驱动的流量是反过来的。
- **FX2 LA 在这条总线上会闪断**：2026-09-30 一次会话里 `conn=3.22 → 3.36 → 3.40 → 3.83`
  之后彻底掉线。设备解析要用 `sigrok-cli --scan` 现场取 `conn=`，写死的地址下一次就不对了；
  采集前发现设备不在总线上就先等，不要拿着旧地址硬采。**闪断期间的采集一律不作数。**
- **逻辑分析仪的每一路都要先证明是活的，再采信它的读数**。2026-09-30 又栽了一次：接好探针后抓 8 路，**每一路跳变都是 0**，而同一时刻 `swd_trigger.py` 正在连续发 SWD（ACK 恒 `0x07` 本身就证明 `SWD_Transfer` 跑完了，四百轮下来上万次时钟边沿）。判定仪器有没有接上：**在接线不动的情况下连续采两轮，恒定电平自己变了就说明输入端是浮空的**（当时 D1 从恒低变成恒高）——仪器在读自己的输入偏置，不是在读板子。工具 `firmware/tools/chan_liveness.py`：每轮之间去动那根探针（接 GND 再接 3V3），对应那一路的跳变数必须变；不变的那路在接上之前不要写进 `--channels`，否则判读脚本会把浮空电平当成真信号。**通道没被证明之前，一次恒定电平的采集不能用来判 SWD 的死活。**
- **未决观察（2026-09-30，需要对照才能信，不要当结论）**：修好上面两条读法问题之后，SWCLK
  确实可见（125 个上升沿，突发间隔约 17 ms，和 `swd_trigger.py` 每轮一次 HID 往返对得上），
  但**波形不干净** —— 100 kHz 方波在 1 MHz 采样下周期应当恒为 10 个样本，实测 124 个间隔散在
  8~15，只有 6 个正好是 10；另有 48% 的时钟周期上「低电平采样」与「高电平末采样」不一致。
  **时钟沿不干净正是「目标恒回 `0b111`」的一个新候选解释**：边沿被目标误判成别的时刻，
  帧就认不出来，而固件侧已经证明协议逐位正确。**但这必须先拿到一个干净的对照**
  （把 SWD 降到 10 kHz，1 MHz 采样下周期应当恒为 50，阈值抖动只会变成不挪动时钟沿的窄尖峰），
  否则分不清是接触电阻/地线不良，还是节点本身的信号完整性问题。**在拿到这个对照之前，
  不要把它写进故障原因。**
- **目标复位线已接上（2026-10-01）**：`PA3` = `U2.18`，网表网名 `DIR_O`，经 `R14`（100 Ω）到
  **H1.11**，这是 H1 上唯一空着的复位通路。原先 `PIN_nRESET_OUT` 和 `RESET_TARGET` 都是空桩
  （`(void)bit` / `return 0`），所以 `DAP_SWJ_Pins` 的 nRESET 位和 `DAP_ResetTarget` 什么也做不了。
  现已实现：NRST 低有效、上电必须为**高**（留低等于把目标焊在复位里）。
  工具：`dap_probe.py --nreset-hold 25`、`--connect-under-reset`、`--reset-target`。
  **探针侧已双向验证**：`--nreset-hold 120` 期间 C4 在 `DIR_O` 上读到 **0 V**（持续 120 秒窗口内），
  释放时回到 3.3 V。**`PA3 → R14 → H1.11` 通路完好**，之前怀疑 R14 没贴是误判（见下面教训）。
  目标侧用跳线把 NRST 直接短到 GND，示波器实测 **0.167 V**，确认目标真的在复位里。
  - **connect-under-reset 已经真正试成过一次，结果是全 `0b111`（60/60）。**
    按 ADIv5，内核被按住复位时调试口**无条件存活**，这正是 connect-under-reset 的全部前提；
    按住复位都读不出，所以**「目标处于低功耗 / 调试域掉线」正式排除**。
  - 踩过的坑：`PORT_SWD_SETUP()` 里的 `#if (DAP_NRESET_ENABLE != 0)` 原本写在 `#define` **之前**，
    预处理器把未定义标识符当 0，**整段 `GPIO_Init` 被丢掉**。表现极具误导性：
    `RESET_TARGET` 在自己的 `#if` 之后，照常编译并返回 1；`PIN_nRESET_OUT` 照常写 BSHR/BCR，
    **而写寄存器在输入态下也照样成功**。所以 `DAP_ResetTarget` 返回成功**证明不了引脚是输出**。
    判据只有两个：引脚读回，和示波器。
  - 推论（同样重要）：**引脚读回为 0 也只证明探针驱了自己的脚，**证明不了线接到了目标。
    `PA3 → R14 → H1.11 → 目标 NRST` 中间断一段，PA3 照样读到 0，而目标从头到尾没被复位过。
    2026-10-01 就是这么白判了一次。
  - **更细的一条：用「PA3 松开 + H1.11 短到 GND，看 PA3 读回」来测通路是无效的。**
    H1.11 和 PA3 之间隔着 `R14` 的 100 Ω，推挽输出对上 100 Ω 到地会被分压到门限之上，
    **读回 1 是正确结果，这个测法根本判不了通断**。当时据此推断「R14 没贴」，是错的。
- **`0b111` 在原理上无法区分「目标不应答」和「线没接到目标」**（2026-10-01 用示波器证明过一遍）。
  ACK `0b111` 的物理含义是**目标把线驱高**；而线没接目标时，探针自己的上拉同样把它拉高。
  两者在示波器上是**逐位相同**的波形。所以盯在探针这一侧的示波器分辨不了这件事，
  不要再花时间试。
  - **SDS824X（10 MΩ 输入）连 AGENTS.md 上面那条「抖动密度法」也做不了。**
    抖动密度能分辨，靠的是 FX2 LA 的 1 MΩ 输入和 40 kΩ 内部上拉分压，把节点拖到阈值附近才抖出毛刺。
    10 MΩ 对 40 kΩ 分压只有 0.004，几乎不加载，**毛刺根本不会出现**。两台表量的是不同的物理量，
    不能互相套用。已实测：目标在 H750 上、线已接通、驱动确认在动，C2 上 SWDIO 在 park 位之后
    连续 70 个时钟**一次跳变都没有**。
  - **唯一能判「目标在不在」的两条路**：① 换一块已知能用的探针读同一套线；
    ② 把探针挪到**目标那一端**的焊盘上看它自己的波形。前者是本项目定的基准，见「判决基准」。
- **H7 的 DBGMCU 不在 `0xE0042000`**，那个地址是 F/L 系列的。H7 在 **`0x5C001000`**
  （出处：ST 器件包 `Keil.STM32H7xx_DFP.2.3.1.pack` 解包后 `stm32h7xx.h` 的 `#define DBGMCU_BASE`）。
  在 H750 上按 `0xE0042000` 读，AP 会规规矩矩回 0（那边没映射），看起来就像"探针读不出东西"——
  其实答案一直都在 `0x5C001000`。工具 `firmware/tools/target_ident.py` 两个基址都读、都打出来。
- **电压标定必须同通道同档位。** 2026-10-01 我在 C2（2 V/div）上标定，却拿去换算
  C3（1 V/div）的读数，把 **5.000 V 读成 1.35 V**，差点当成"目标没供电"。
  换算前一律先做一次**同设置**标定：同一路、同一 V/div、同一 offset。

| 工具 | 什么时候用 |
|---|---|
| `firmware/tools/dap_probe.py --dp-loop 60` | **跑任何新结论之前先跑它。** 统计同一条 DP 读重复 N 次的 ACK 分布。分布集中在一个值上才有判读价值；散开说明后面所有基于单次 ACK 的结论都不成立 |
| `firmware/tools/dap_probe.py --dp-scan` | 逐个读/写 DP 四个寄存器，逐次报 ACK。查"某个寄存器/读写方向特例" |
| `firmware/tools/dap_probe.py --turnaround-scan` | 周转 1~4 全扫（数据相位关/开）。查"等待不够" vs "目标不应答" |
| `firmware/tools/dap_probe.py --nreset-hold 25` | 按住 nRESET 若干秒，配合示波器量复位通路。**`DAP_ResetTarget` 返回 1 证明不了引脚是输出** |
| `firmware/tools/dap_probe.py --connect-under-reset` | 按住复位读 DPIDR。「调试域掉线」的标准解法 |
| `firmware/tools/target_ident.py --probe <SN>` | 认目标型号。**探针无关**，换探针只改 `--probe`，所以它同时就是判决工具。H7/F-L 两个 DBGMCU 基址都读 |
| `firmware/tools/ref_probe.py --list` | 列出总线上的 CMSIS-DAP 候选。**用 `--serial` 指定要哪块**，别用"挑第一块" |
| `firmware/tools/swd_decode.py <C1.csv> <C2.csv>` | **解 SWD 线上波形**。自动判别哪一路是时钟（细段严格交替 + 宽度方差小）、哪一路是数据，再解请求帧。**不采信任何人工标注的通道对应关系** —— 这是 2026-10-02 连着两次误判「接反」的教训所迫 |

## 技能

| 技能 | 何时加载 |
|---|---|
| [moepcb-led-patterns](.agents/skills/moepcb-led-patterns/SKILL.md) | 改灯效、加光效、调相位/亮度/情绪层、排查动画不对；先读它再动 `led_animation.c` |
| [sds804xhd-capture](.agents/skills/sds804xhd-capture/SKILL.md) | **抓示波器波形之前先读它。** 估事件长度、选时基、触发点推左、触发条件与单次武装；含 `AUTO`/`RUN` 清帧、MCP 只导 5M/50Mpts、min/max 包络、先截图后导数据这几个坑，以及自检与基线纪律 |

## WS2812 调试约束

- 光效设计范式（相位扇、样式族、全局 morph、时序常量）见技能 `moepcb-led-patterns`。
- **C 的 `%` 保留被除数符号，和 Python 不同**：`(uint8_t)((cnt - phase) % 40)` 在 `cnt < phase` 时得到 `246~255` 而非正确值。用 Python 复核这段算术会得出相反结论。`led_animation.c` 用 `WrapDelta()` 归一。
- **随机数发生器的步数不能随事件变化**：`NextRandom()` 的 LFSR 输出线性相关，事件多抽 2 步就会让抽样相位漂移（实测 icy 命中率从 0.500% 掉到 0.380%）。`MixRandom()` 负责打断相关性。
- WS2812 数据输出使用 `firmware/dap/ws2812.c` 的裸机 RISC-V 汇编时序；当前 CH32V208 启动环境中，不要在发送函数内读写 `mstatus` CSR。实测这会使程序在第一个数据位输出前停住。
- 发送修复后的实测波形约为 `800 kHz`、高电平约 `340 ns`，可作为逻辑分析仪的基本判据。
- WCH QingKe V4 的 SysTick 轮询计时必须置 `STK_CTLR` 的 `STRE`（bit3，自动重装载）。`STRE=0` 时计数器越过 `CMP` 后继续递增，`CNTIF` 只置位一次，非阻塞计时会永久停在第一帧；重写 `CMP` 无法重启已在运行的计数器，只有 `INIT`（bit5）能重新装载 `CNT`。SDK 参考：https://github.com/openwch/ch32v20x ；寄存器参考：QingKe V4 Microprocessor Manual System Timer 章节。
- 排查时先烧录持续重复的固定红色帧，再判断数据线是否有波形；只在启动阶段发送一帧容易因错过触发而误判为无输出。
- `reimu` 使用 PB13/PA2 双路输出；`cirno` 使用 PA2 单路输出。若无波形，先用对应引脚输出低频方波验证 GPIO、时钟和外部连接，再继续调整 WS2812 时序。
