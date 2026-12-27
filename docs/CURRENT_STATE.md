# 当前状态（唯一真相源）

> **本文件是当前状态的唯一真相源。** 任何与本文件冲突的记述都是历史归档或已作废结论。
> 排障历史在 `docs/ARCHIVE/`，**不可作为当前结论引用**。

- 最后更新：2026-12-12
- 变更原因：**两块 MoEPCB 的点对点发现/交互上机通过**（Central 扫描→连接→NUS 发现，
  HELLO/心跳/WINK 双向，掉电重连恢复）。见 §7.5。
- 2026-10-25 变更原因：**对端扫描（Peripheral + Central 共存）上机验收 7/7 PASS** ——
  同一镜像既广播/被 NUS 连接、又持续收对端广播（连接期间扫描速率 47.7/s vs 空闲
  46.0/s）。Observer 版否决、Central 版通过的完整证据见 §7.4 与
  [`docs/BENCH_LOG.md`](BENCH_LOG.md) 2026-10-18 末两条。
- 同日订正：§7.4 里「5 Hz 连发时 1.38 倍上升」**已撤销** —— 该 5 Hz 实际只有
  0.29 帧/秒（MTU 23 下 60 B 载荷是 70 B 帧、单次写中位 3.3 s），涨落是环境漂移；
  `device_info_events` 计的是全房间广播，只能同窗口内比较。见同日 BENCH_LOG 末条。
- 2026-10-25：运行镜像的**触摸层**改了（头部负向响应 → `|delta|` 判定、阈值 80、
  采样窗 239.5 周期 / 充电 800 循环），触摸轮询由约 1.1 ms 升到约 2.9 ms（每 20 ms，
  阻塞在主循环而非中断）。**本文件 §2 的 SWD/VCP 结论是这次改动之前测的，之后未复测**；
  上探针台时先按 §2.1 的 1 kHz 基线复核一遍。触摸本身见 `AGENTS.md`「cirno 分支硬件事实」。

---

## 1. 测试条件

| 项 | 值 |
|---|---|
| 目标 | STM32H750VBT6（`DBGMCU_IDC` DEV_ID `0x450`） |
| 本探针 | `1a86:8019`，产品名 `CirnoMoePCB`，**无序列号**（iSerial=0，2026-10-08 起），接在 target 上 |
| 判决基准探针 | Horco `faed:4873`，serial `88cc9289`（**插拔后会变，用前先 `pyocd list`**） |
| 示波器 | SIGLENT SDS824X HD，`192.168.10.2:5025`（LAN 裸 SCPI），**10x 探头** |
| 工具版本 | pyocd `0.45.1`；OpenOCD `0.12.0-01004-g9ea7f3d64-dirty` |
| SWD 时钟 | OpenOCD：DP 全档可读，examination 低速稳、台面 flaky；pyOCD（正确单位）：1–1000kHz 全过（§2.1） |
| 连接模式 | pyocd `-f 1kHz -M attach`（⚠️ `-f` 单位 Hz）；OpenOCD `adapter speed 1` |

> 一次只能有一块探针的 SWD 线接在 target 上。详见 `docs/PROBES.md`。

---

## 2. 当前工具能力

> ⚠️ **2026-10-06 实测推翻了上表的时钟条件。**
> **100 kHz 现在读不出 DP，必须降到 1 kHz。** 下面 2026-10-04 那一版的 PASS 数字
> 本身仍成立，但它们**只在低速下可复现**。任何「pyocd/OpenOCD 可用」的引用都必须带
> `-f 1kHz` / `adapter speed 1`（pyocd 单位 Hz，OpenOCD 单位 kHz），否则会得到 `Unexpected ACK '5'` 与 `cannot read IDR`，
> 看起来像探针坏了。

### 2.1 速率判决（2026-10-06 实测，两镜像一致）

基线镜像 `cirno_usb_dap_native_runtime.bin` 与 VCP 镜像
`cirno_usb_dap_native_runtime_vcp.bin` **得到完全相同的阈值**
（基线镜像现在不再随构建产出，需要时 `make usb-dap-native-runtime` 现编；出货只有 VCP 镜像）：

| SWD 速率 | OpenOCD | pyOCD（2026-10-08 用正确单位重测，VCP 镜像） |
|---|---|---|
| **1 kHz** | ✅ `DPIDR 0x6ba02477`，M7 r1p1，8 断点 4 监视点，**寄存器读得出** | ✅ `readdp 0x00=0x6ba02477`，`read32 0x5C001000=0x20036450` |
| 5 kHz | ⚠️ DPIDR 读得出，`cpu0` examination 失败 | ✅ DPIDR + `read32` 均通过 |
| 10 kHz | ⚠️ DPIDR 读得出，`ap2`/`cpu0` examination 失败 | ✅ DPIDR + `read32` 均通过 |
| 50 kHz | ❌ `cannot read IDR` | ✅ DPIDR + `read32` 均通过 |
| 100 kHz | ❌ `cannot read IDR` | ✅ DPIDR + `read32` 均通过 |
| 1000 kHz | ❌ `cannot read IDR` | ✅ DPIDR + `read32` 均通过 |

> ⚠️ 2026-10-08 更正：pyocd `-f` 的单位是 **Hz**（`--help` 确认），历史测试带的
> `-f 1` / `-f 10` 实际跑的是 1Hz / 10Hz（示波器实测 SWCLK 1.11Hz），读不出是必然，
> 与探针无关。OpenOCD `adapter speed` 单位是 kHz 那列不受影响。
>
> ⚠️ 未解释项（不得声称根因）：同一探针、同一目标，pyOCD 在 50–1000kHz 下 DP/寄存器
> 全过，而 OpenOCD 在 50kHz 及以上连 DP 都过不了。两侧行为不一致的原因未定位；
> 在定位前，速率结论必须按工具分别记录，不合并。

**干净阈值在 10–50 kHz 之间；全功能（examination + 寄存器读）只在 1 kHz 成立。**

### 2.2 完整验证（2026-10-06，基线镜像，OpenOCD @ 1 kHz，连测 3/3 稳定）

| 能力 | 判定 | 关键证据 |
|---|---|---|
| 读 DPIDR | **PASS** | `0x6ba02477`，与文档旧值一致 |
| 读 `DBGMCU_IDC(0x5C001000)` | **PASS** | `0x20036450`，DEV_ID `0x450`，与文档旧值一致 |
| 读 CPUID | **PASS** | `0x411fc271` = Cortex-M7 r1p1 |
| OpenOCD `init` + target examination | **PASS** | `Cortex-M7 r1p1 processor detected`，8 断点 4 监视点 |
| pyOCD 读 DPIDR / 寄存器 | ✅ 1kHz 下通过（2026-10-08） | `readdp 0x00=0x6ba02477`，`read32 0x5C001000=0x20036450`；历史「不能用于读寄存器」是用错单位测出来的，已作废 |
| OpenOCD `program` + `verify` + `reset` | ⏳ 未复测（2026-10-04 PASS） | 本轮未重跑 |
| pyOCD 烧录 | ⏳ 未复测（2026-10-04 PASS） | 本轮未重跑 |

`0x5C001000` OpenOCD 与 pyOCD 在 1 kHz 下都能读出（2026-10-08：pyocd `-f 1kHz` 下 `read32` = `0x20036450`）。
旧结论「只有 OpenOCD 读成功过」是用错 pyocd 速率单位（1Hz/10Hz）测出来的，已作废。
**全功能（examination + 寄存器读）只在 1 kHz 成立。**

### 2.3 速率退化的成因：**未定**

- ✅ **不是 VCP 引入的。** 基线镜像与 VCP 镜像阈值**完全一致**（同上表）。
- ✅ **不是 target 没接。** 本轮 target 确认接好，`0x5C001000` 读出 `0x20036450` 证明
  目标确实在应答。
- ✅ **不是探针逻辑坏了。** M7 内核被正确识别，8 断点 4 监视点。
- ⏳ **物理原因未定位。** 与 `docs/ARCHIVE/` 里那批「20/20 全 `No ACK` 随后恢复」
  的现象同类：**都是 SWD 电气边沿裕量不足，时好时坏**。
  嫌疑（**均未测**）：H1 排针杜邦线过长/接触不良、`nRST` 通路 `R14→PA3` 的影响、
  目标板供电与地回路、探针 `CLK_O`/`DIO_O` 驱动能力。
  ⚠️ **不要把这些当结论** —— 只测到「1 kHz 稳、50 kHz 不行」这一条现象。

### 2.4 旧记录（2026-10-04）

| 能力 | 判定 | 关键证据 |
|---|---|---|
| pyOCD 读 DPIDR | PASS 23/23 | 唯一值 `{0x6BA02477}` |
| pyOCD 读 `DBGMCU_IDC(0x5C001000)` | PASS 23/23 | 唯一值 `{0x20036450}` |
| OpenOCD `init` + target examination | PASS 5/5 | `ap2`/`cpu0` 双 `examine-end`，8 断点 4 监视点 |
| OpenOCD `program` + `verify` + `reset` | PASS | `Programming Started` → `Verified OK` → `Resetting Target` |
| pyOCD 烧录（默认） | 仅校验 | `identical 82944 bytes (81 pages)`，擦除/编程均为 0 |
| pyOCD 烧录（`-e chip`） | PASS | `Erased chip, programmed 82944 bytes (81 pages)` |

OpenOCD 选探针用 `cmsis_dap_vid_pid 0x1a86 0x8019`（无序列号后 `adapter serial` 已失效），未误选 Horco。
pyOCD 的 UID 无序列号后由端口推导，换口就变，每次 `pyocd list` 现取。

### 判定边界（重要）

- **默认 pyocd 的 `identical` 不等于写入成功。** 它表示目标内容已与镜像相同，于是跳过擦除与编程。验证写入能力必须加 `-e chip`。详见 `docs/FLASH.md`。
- 以上均为**目标内容已与镜像一致**这一前提下的结果；首次烧入不同镜像的路径未单独验证。
- **2026-10-06 已作废的旧边界**：原写「时钟上限历史上记为 100 kHz 可用、200 kHz 不行，本轮未复测」。
  实测是 **100 kHz 已不可用**，见 §2.1。

---

## 3. 探针清单

| 探针 | VID:PID | Serial | pyocD | OpenOCD | 备注 |
|---|---|---|---|---|---|
| **本仓库 ReimuMoePCB** | `1a86:8019` | 无（iSerial=0） | ✅ | ✅（vid_pid 选中） | 当前测试对象 |
| Horco（新，判决基准） | `faed:4873` | **每次插拔都变** | ✅ | ✅ | 本轮 `88cc9289`，20/20 |
| Horco（旧） | `faed:4870` | `700414658431` | ❌ | ❌ | 被 Windows 虚拟机 USB 直通占用，主机侧 claim 不上 |
| XRDAP | `0d28:2040` | — | ❌ | ✅ | 历史参考探针；pyocd 不驱动它 |

**Horco 的 pyocd 路径已实测可用（20/20）**，旧文档「参考探针只能用 OpenOCD」的说法已作废。详见 `docs/PROBES.md`。

---

## 4. Target 身份与镜像

| 项 | 值 |
|---|---|
| 芯片 | STM32H750VBT6（Cortex-M7 r1p1，CPUID `0x411fc271`） |
| DPIDR | `0x6BA02477` |
| `DBGMCU_IDC` | `0x20036450`（DEV_ID `0x450`）—— **H7 的 DBGMCU 基址是 `0x5C001000`，不是 `0xE0042000`** |
| Flash | 单 bank，128 kB，基址 `0x08000000`（OpenOCD `stm32x_probe` 实测） |
| 向量表实测 | `0x08000000: 20020000 0800f761 0800ec11 0800ec13` |
| 烧录镜像 | **不在本仓库**，见 `docs/FLASH.md` 的绝对路径与 sha256 |

> 目标固件在 2026-10-03 之后被换过：旧样本记录 reset 向量 `0x08013e59`，当前为 `0x0800F761`。比对向量值必须注明时间。

---

## 5. 示波器事实

| 项 | 实测值 |
|---|---|
| 通道归属 | **C1 = SWCLK，C2 = SWDIO** |
| 归属判据 | 5 ms 内 C1 有 126 个上升沿、C2 仅 3 个；C1 周期 9.4380 µs、离散度 1.00%、占空比 50.7% |
| 时钟频率 | 105.95 kHz（面板三次读数 103.8 / 104.2 kHz，量级一致） |
| 空闲电平 | SWCLK ≈ 0 V（低），SWDIO ≈ 3.3 V（上拉） |
| 线复位 | **51 高 / 16 低 / 51 高**，拆成 3 个 USB 包，段间有往返空档 |
| 窗口 | 50 ms/div 可容纳完整命令波形；500 µs/div 时 CSV 恰好覆盖整屏 |

**旧文档「CH2=clk、CH1=dio」已被本次实测推翻**，不要引用。归属必须用周期性/跳变判定，不采信标签。抓取纪律见 `AGENTS.md`「不可违反的实验纪律」第 12 条（示波器纪律：10x 探头、先截图后导 CSV、`STOP` 后不发 `AUTO`/`RUN`/`WFSU`）。

---

## 6. 虚拟串口（CDC-ACM + USART3 桥）—— 已实现，**未上机**

`usb-dap-native-runtime-vcp` 目标在复合设备上加了第三个接口：USB CDC-ACM 虚拟串口，
对接 **USART1**（**PA9 = TX = H1.2，PA10 = RX = H1.4**，据 cirno 网表
`'$1N175' ; R6.1 U6.2` / `PA9 ; R6.2 U2.44`）。设计与用法见
[`firmware/tools/VCP_SERIAL.md`](../firmware/tools/VCP_SERIAL.md)。

| 项 | 状态 |
|---|---|
| 编译 / 静态检查 | ✅ 全部 target 通过 |
| 描述符结构正确 | ✅ `firmware/tools/check_cfg_desc.py` PASS |
| USART1 中断槽位正确 | ✅ `.vector[53] == USART1_IRQHandler`，与 `USART1_IRQn = 53` 一致 |
| **USB 枚举** | ❌ **未测** |
| **字节传输** | ❌ **未测** |
| **PA9 上真有波形** | ❌ **未测** |
| **DAP 是否退化** | ❌ **未测**（理论上不该，见下） |

- PA9/PA10 是 USART1 的**默认**复用引脚，**不开也不写 AFIO**。
  SDK 的 `GPIO_PinRemapConfig()` 会往 AFIO 的 SWJ 位灌垃圾（`tmpreg |= ~DBGAFR_SWJCFG_MASK`），
  而本探针的 SWD 通路依赖那些位，所以刻意不碰。
- 配置描述符从 64 字节（2 接口）变成 130 字节（3 接口 + 1 个 IAD），
  EP5/EP6/EP7 是这块硬件最后三个端点，用完没有余量。
- 描述符改动全部在 `#ifdef REIMU_CDC_VCP` 内。无 VCP 的 `cirno_usb_dap_native_runtime.bin`
  的**描述符与初始化顺序仍与基线一致**；
  2026-10-18 起它多了两条 DAP 厂商子命令（0x13/0x14 崩溃记录，见 §7.3），
  体积从 23020 → 22944 B（只影响 `DAP_vendor.c`，未链故障模块、无 IWDG）。
  VCP 镜像出问题就烧它（`make usb-dap-native-runtime` 现编，`build.sh` 不产它）。
- 「DAP 不会退化」目前是**推理**：接口 0 仍是 HID、产品字符串 `"CMSIS-DAP"` 未变，
  多出的 CDC 接口 pyocd/OpenOCD 都应忽略。⚠️ pyocd 默认优先选 v2，
  而 v2 之上多了第三个接口 —— **这条路径必须实测，不能引用本行当结论。**

---

## 7. 未解释项（不要下结论）

### 7.1 SWD 只能跑 1 kHz（**当前最要紧的未解项**）

2026-10-06 实测：50 kHz 及以上全部连不上 DP，**1 kHz 才能完整 examination + 读寄存器**
（见 §2.1、§2.2）。

- ✅ **已排除**：VCP 改动（基线与 VCP 镜像阈值逐档一致）、target 未接
  （`0x20036450` 读得出）、探针逻辑故障（M7 r1p1 被正确识别）
- ⏳ **未定位物理原因。** 嫌疑（**都未测**）：杜邦线过长/接触不良、`nRST` 通路影响、
  目标供电与地回路、`CLK_O`/`DIO_O` 驱动能力
- ⚠️ **不得声称固件或硬件有根因。** 只测到现象，没测到机制。

下一步（唯一有价值的实验）：**换短线/紧固 H1.7(H1.9) 后重跑 §2.1 速率扫描。**
若阈值随之移动 → 接触/线长是决定变量；若阈值不动 → 转向探针侧驱动能力，
用 `swd-selftest` 镜像在**不接 target** 的前提下测 `CLK_O`/`DIO_O` 波形边沿。

### 7.2 历史暂态 `No ACK`

**曾出现一次 20/20 全 `No ACK`（本探针，pyocd），随后同一台面变成 23/23 全通、OpenOCD 5/5 全通。原因未定位。**

- 该 `0/20` 是**历史暂态，不是当前诊断结论**
- 两轮之间唯一的物理变化是示波器探头接到了 SWD 线上；**未做「拔掉探头」的 A/B**，因此不能断言因果
- 也可能是 SWD 线接触、目标状态等暂态因素
- ⚠️ **2026-10-06 更新**：§7.1 测到的 1 kHz 阈值与这条很可能**是同一类问题**（SWD 电气裕量），
  但**没有证据**说明 7.2 那次暂态就是 7.1 的表现，不许合并成一条结论。

### 7.3 BLE 合并镜像（USB + BLE 单镜像）—— **2026-10-18 上机通过（含连接/NUS）**

`usb-dap-native-runtime-vcp` 现在带 `-DMOEPCB_BLE_RUNTIME`：同一个镜像里既有
CMSIS-DAP（HID + v2）、CDC 虚拟串口，也有 WCH BLE v1.4 Peripheral（NUS）。
2026-10-18 前它一进主循环就死（USB 挂着但拿不到描述符、灯带一帧不亮）；**已修好并上机复验**，
同日用主机 GATT client 验过连接、NUS 收发、重复帧、未知命令和断开重连。

| 项 | 状态 |
|---|---|
| 编译 / 静态检查 | ✅ 五个相关 target 里四个能链（`ble-central` 是设计上的 `BLOCKED` 占位） |
| NUS 服务注册 | ✅ GATT client 发现 NUS 服务、RX(0x…02)/TX(0x…03) 与 CCCD；CCCD 可写为 notify |
| 连接 / NUS 收发 | ✅ PING/PONG 5 B 与 100 B（6 个 ATT 分片）均通过；`MTU=23` |
| 重复 / 未知帧 | ✅ 重复 PING 走缓存重放；无业务处理器的 COMMAND 回 `ERROR`（`01 10 seq`） |
| 断开重连 | ✅ 断开后广播恢复，重连后 PING 通过（WCH 栈不会自行恢复广播，已在 link-terminated 里补） |
| 链路计数诊断 | ✅ `python3 firmware/tools/ble_diag_read.py --link`（vendor 0x15，15 个计数器） |
| 合并镜像进主循环 | ✅ 2026-10-18 上机：`stage=0x14 STARTED`、`state=2 ADVERTISING`、`heartbeat` 3.39e6→6.16e6 持续增长、`--fault` = `kind=0 NONE`、灯带正常流动（用户目视） |
| 空中可见性 | ✅ `bluetoothctl`（hci0，20 s）发现 `MoEPCB-4EE0`（`E0:4E:7A:1C:F9:3D`，与 UID 前 6 字节逆序一致） |
| DAP/SWD 通路 | ✅ 未退化：`dap_probe.py --swd` `DAP_Info` 7/7、`DAP_Connect/SWJ_*` 应答正常 |
| 崩溃/卡死定位 | ✅ `mcause=2 / mepc=0xBEEF0080` 已解释并消除（基带中断入口从未 `mret`，见下） |

同日修掉的三处链路缺陷（都能单独让 NUS 看起来“没通”）：

1. **首个响应帧 CRC 失效**：连接代数标志 `0x80` 在编码之后才写进 flags，CRC 仍按
   `0x00` 计算，任何合规 peer 都会丢弃该帧。现在写入标志后重算 CRC（`moepcb_wireless_link.c`）。
2. **同步 notify 完成重入**：WCH V1.4 在 `GATT_Notification()` 内同步回调完成，
   而 `kick_tx()` 在回调返回后才置 in-flight，导致同一分片被重复发送、队列永久卡住。
   现在先置 in-flight 再调用后端（`moepcb_ble_transport.c`）。
3. **busy 分片无重试**：一帧响应一次性交给 transport，栈按连接事件只接受有限个通知，
   尾片被拒后没有任何调用再 kick 它。新增 `MoEPCB_BleTransportService()` 在主循环重试
   （70 B PONG 曾只发出 3/4 个通知）。

边界：`MTU` 仍是 23（未做 MTU exchange）；100 B 帧在 30 ms 写间隔下通过，更大帧未测。
另有一条**未定位**观察：`--fault-clear`（`NVIC_SystemReset()`）后固件自报 `ADVERTISING`
但空口不可见，重新插拔（POR）后恢复；修复后未复测，不能归因。

**根因（静态定位 → 上机证实）**：本工具链（`riscv32-esp-elf-gcc 8.4`）**忽略**
WCH 的 `interrupt("WCH-Interrupt-fast")` 属性，于是 vendor/BLE 库的
`void BB_IRQHandler(void){ BB_IRQLibHandler(); }` 被编成**裸尾跳**
（`j BB_IRQLibHandler`，函数仅 4 字节）。`BB_IRQLibHandler` 是普通 C 函数、以 `ret` 结尾，
**不会 `mret`**：第一次基带中断就把陷阱帧留在栈上（`sp` 永久偏移、`mstatus.MIE` 不恢复），
随后按错位基准弹栈读到 `main` 常驻在 `s3` 的 `0xBEEF0080`（复位键值）并跳过去 →
非法指令，`mepc` 记录成该值。广播开启正是基带首次活动，故死在 `GAPROLE_STARTED` 后 11 轮。
同一路径同一判据的对照：修复前 `heartbeat=11` + `kind=1 HARDFAULT`，
修复后 `heartbeat` 3.4e6 起且无记录。

- 修复：`dap/moepcb_ble_irq.c` 改为**裸汇编包装**（存全部 GPR → `call BB_IRQLibHandler` → 恢复 → `mret`），
  与 lib 自己的 `LLE_IRQHandler`、本仓库的 `USBFS_IRQHandler` 同形；vendor 源码镜像
  `wch-broadcaster-at2401c` 改用 `dap/wch_broadcaster_compat/ch32v20x_it.c` 并链接同一份桥
  （该基线镜像此前也带同一缺陷，是 RF 实验里的混淆项）。
- 闸门：`firmware/tools/check_irq_mret.py` 按向量表逐条判定"入口能否 `mret`"，
  已挂进全部 BLE 目标与 `make check-ble-irq`；全树审计 0 处遗留
  （唯一例外是 vendor `HAL/RTC.c` 的 `RTCAlarm_IRQHandler`，本仓库任何镜像都进不去
  —— 唯一使能它的 `SLEEP_Init()` 无人调用 —— 按镜像显式 `--allow` 并注明理由）。
- 机制、证据链与复验读数见 [`docs/BENCH_LOG.md`](BENCH_LOG.md) 2026-10-18 两节。
  下次跑 RF/PA 实验前先看该镜像 `--fault` 是否有记录，避免把「上次的死」当成「这次的死」。

- 结论边界：**「灯带一帧不亮」只能说明 CPU 没跑完 BLE 初始化或第一轮主循环**，
  **不能**据此声称根因在 BLE 库 / LL 初始化 / PA 控件中的哪一个。
- 手段：复位不清的 RAM 记录（`.noinit`）+ IWDG + report 模式，
  `python3 firmware/tools/ble_diag_read.py --fault`（读）、`--fault-clear`（清并回正常路径）。
  布局与判读表见 [`firmware/tools/BLE_DIAG.md`](../firmware/tools/BLE_DIAG.md)。
- BLE 镜像里主序已改为 **USB 先于 BLE 启动**（非 BLE 镜像顺序未动），
  用来区分「USB 没枚举」与「枚举后没人服务」。
- 排查历史（阶段码 0x0F → NUS 长度 bug 的机制、libwchble.a 反汇编依据）见
  `a4f0ae0` 提交信息与 `BLE_DIAG.md` 的判读表。
- 手段：复位不清的 RAM 记录（`.noinit`）+ IWDG + report 模式，
  `python3 firmware/tools/ble_diag_read.py --fault`（读）、`--fault-clear`（清并回正常路径）。
  布局与判读表见 [`firmware/tools/BLE_DIAG.md`](../firmware/tools/BLE_DIAG.md)。
- BLE 镜像里主序已改为 **USB 先于 BLE 启动**（非 BLE 镜像顺序未动），
  用来区分「USB 没枚举」与「枚举后没人服务」。
- 排查历史（阶段码 0x0F → NUS 长度 bug 的机制、libwchble.a 反汇编依据）见
  `a4f0ae0` 提交信息与 `BLE_DIAG.md` 的判读表。

### 7.4 对端扫描（Peripheral + Central 共存）—— **2026-10-18 上机 7/7 PASS**

交互灯效想知道「附近有没有另一块 MoEPCB」，需要一个镜像同时**广播/被连接**和
**收对端广播**。目标 `usb-dap-native-runtime-observe`（VCP 镜像 + 扫描角色）。
**结论：共存成立**（同一镜像既广播/被 NUS 连接，又持续收对端广播，连接期间扫描不降速）。
镜像 `207436` B，抹时间戳 SHA `e6625d9f…126efa43f`，`--fault` 指纹 `0xCF59D41C`。

- Observer 角色**已上机否决**（2026-10-18）：`stage=0x13 START_FAIL` /
  `detail=0x02 INVALIDPARAMETER`、0x16 `init_status=0x18 bleInvalidRange`，
  **固件自报 `state=2 ADVERTISING` 而空口 0 条 `MoEPCB-`**，
  `ble_observe_accept.py` 6/6 FAIL。原因（`role.o` 逆向，已读码未单步）：
  Peripheral/Broadcaster/Observer 共用一个 `gapRole_TaskID` 槽。
  ⚠️ 旧镜像的三个状态字读出 `0` 是**假成功**（初值为 0），别当证据。
- 改走 **Central** 角色（有自己的 `gapCentralTaskID`，可升为 master+slave
  `profileRole=12`，`GAP_DeviceInit()` 有对应分支），与 vendor `CentPeri` 例程同构。
- 顺序承重：`PeripheralInit → PeerScanRoleInit → PeripheralStartDevice → PeerScanStart`。
  反序不会崩，但会「配好却从未初始化」，表现为永远扫不到东西。
- 读数：`python3 firmware/tools/ble_diag_read.py --observe`（vendor 0x16，15 个 u32）；
  状态字用哨兵 `0xFFFFFFFF` 表示「该步从未走到」，不会与 `SUCCESS(0)` 混淆。
  **判据：看到 `FFFFFFFF` 才说明新版在跑；看到 `0` 还是旧 Observer 镜像。**
- 验收：`python3 firmware/tools/ble_observe_accept.py`（7 条判据，两轮全 PASS）。
- 实测速率：空闲 43–46 device-info/s、`discovery_events` 1.00/s（设计值 1 s 一轮）；
  NUS 连着时 47.7/s（比值 1.04，**扫描不受连接影响**）。
  ⚠️ `device_info_events` 计的是 `GAP_DEVICE_INFO_EVENT`，即**环境里所有广播源**，
  绝对值会随房间换档（同一板子两段会话分别坐在 44–48/s 与 29–32/s）。
  **只能同窗口内比较**（用主机侧扫描做基准归一化后，有流量 1.16 vs 空闲 1.11，无差别）。
  原先「5 Hz 连发时 1.38 倍上升」**已撤销**：那个 5 Hz 实际只有 0.29 帧/秒
  （MTU 23 下 60 B 载荷 = 70 B 帧，单次写中位 3.3 s），涨落来自环境漂移。
- ⚠️ `init_done_events` 整场为 0：开扫走的是 `MoEPCB_BlePeerScanStart()` 里
  500 tick 一次性兜底，**不是** init-done 事件。该兜底承重，删了会静默停扫。
- 地址字节序已确认：`last_addr_bytes` 为**栈序**（主机打印的反序），
  同窗对照 54/59 反序命中、正序 0；广播前 8 字节与 `manufacturer_data` 相同 3/3。
- ⚠️ 本轮未测：SWD/烧录通路（`openocd` 三档全 `cannot read IDR`、`pyocd` `No ACK`；
  按纪律不据此说探针坏，`dap_probe.py --swd` 7/7）、广播间隔实测 ≈1 s 而设定 100 ms
  （**原因未定位**）、MTU 仍 23。
- 链路吞吐（MTU 23，主机 `bleak`，序号全程单调）：5 B 载荷（15 B 帧）
  **2.0–2.2 写/秒**、中位写延迟 390 ms；60 B 载荷（70 B 帧）**0.29 写/秒**、
  中位 3.3 s，PONG 9/9。3.3 s 的成因**未拆解**（怀疑 70 B 帧走长写 + 固件按 20 B
  分片每片一 notify），不作结论。
- ⚠️ 固件按**序号单调**判重：测试脚本若每个窗口把 seq 重置回 1，重放的低序号会被
  静默丢弃（`duplicates++`，`rx_frames` 涨而 `tx_frames` 不涨），看起来像「丢帧」。
  一次 no-response 洪泛（5759 写/秒）把 `tx_dropped` 推高 **+227**（链路层队列满的
  计数，非静默丢），板子未受影响。
- 机制与全部数字见 [`docs/BENCH_LOG.md`](BENCH_LOG.md) 2026-10-18 末两条。

### 7.5 两块板之间的发现与交互（Central + Peripheral）—— **2026-12-12 上机 PASS**

`usb-dap-native-runtime-ble-central` 已解禁，与出货 VCP 镜像配对使用：

| 板 | 镜像 | 角色 |
|---|---|---|
| A | `build/cirno_usb_dap_native_runtime_vcp.bin` | Peripheral：广播 NUS，接受一个连接 |
| B | `build/cirno_usb_dap_native_runtime_ble_central.bin` | Central：扫描 NUS UUID + `MoEPCB` 名，连接、发现 NUS、写 CCCD |

Central 绑定（`moepcb_ble_central_runtime.c`）按 WCH `CentPeri` 顺序：
`GAPRole_CentralInit → GATT_InitClient/RegisterForInd → CentralStartDevice →
CentralStartDiscovery → GAP_DEVICE_DISCOVERY_EVENT 后 EstablishLink →
MTU / 服务 / 特征 / CCCD → READY`。会话层（`moepcb_peer_link.c`）在 READY 后发
HELLO，之后每 2 s 一条 EVENT 心跳；触摸头部（或 `--wink`）发 WINK COMMAND，
对端用 `LED_Activity_Event()` 闪一次。

实测（两块 `CH32V208WBU6`，UID `…A7:53` 的板跑 central、`…AE:53` 的板跑 peripheral）：

| 项 | 读数 |
|---|---|
| 发现/连接 | `matches 1`、`connect_tries 1`、`connected 1`、`connect_failures 0`、`mtu 23`、`state READY` |
| 会话 | 双方 `hello_tx 1` / `hello_rx 2`（命令+应答）、`heartbeat 8/8`、`peer_seen 1` |
| 链路 | `rx_frames 10` / `tx_frames 10`、`responses 1`、`retries/timeouts/duplicates 0` |
| WINK 双向 | central `--wink`：central `wink_tx 1`、peripheral `wink_rx 1`、`wink_ack 1`；反向同 |
| 掉电重连 | 拔插 peripheral 后 central `connected 3→4`、`terminated 2→3`、`matches 3→4`，会话恢复 |
| USB/DAP | 两块仍被 `pyocd list` 识别为 `Cirno CMSIS-DAP` |

上机前修掉的三个缺陷（都曾单独让链路“看起来通/不通”）：

1. **在 `GAP_DEVICE_INFO_EVENT` 里直接建链**：42/42 次 `GAP_LINK_ESTABLISHED_EVENT` 失败。
   改到 `GAP_DEVICE_DISCOVERY_EVENT`（扫完窗口，vendor 顺序）后一次成功。
2. **WINK payload 只发 cause（0x01）**：对端按 HELLO 处理，于是“有应答但接收端不闪”。
   改为 `[opcode 0x02, cause]`。
3. **请求超时按 Service 调用次数计（1000 次 ≈ 几毫秒）**：主循环远快于 1 kHz，
   HELLO 应答总在超时后到，`responses 0`、`retries/duplicates` 上涨。
   增加 `MoEPCB_WirelessLinkSetTimeSource(LED_Animation_Millis)`，超时改为 1500 ms。

读数命令：`ble_diag_read.py --central`（0x1D）、`--peer`（0x1E）、`--wink`（0x1F）。
⚠️ `--fault-clear` 只在 report 模式真正复位；健康板上它只置清除标志。所以重连验收
用了一次普通掉电重上电，不用该命令。

---

### 7.6 Studio 临时控灯和同步分支（仅宿主验证）

19b1969 修正待同步时本地偏好丢失、重复同步未重置、同步帧清空本地反馈。
USB 0x22/0x23、BLE 0x31/0x30 的 Studio 传输按固件向量测试；BLE 控灯要求实体键确认。
2026-12-15 已实测：USB 0x22 身份与串口一致；USB 0x23 locate-only 通过且 0x1A 保存计数不变；
BLE 0x31 身份一致；BLE 0x30 未按实体键被拒绝（0x65 00）；电脑 BLE 连接会暂停发现并在断开后约 2.1 s 恢复。
未验收：0x30 按住实体键的放行路径、USB 改图案/亮度的实机与本地恢复、反馈后像素一致性。
连接模式 71.38% 的原始记录随 `/tmp` 丢失；发现模式 30 s 达 98.30%（见 §7.7）。

### 7.7 发现与固定伙伴（nearby 30 秒同步 PASS）

nearby 同镜像双板，扫描广播、不建板间连接。固定伙伴按完整六字节地址筛选，非加密绑定。
见 firmware/tools/NEARBY.md；0x24 是发现遥测，0x21 只表示连接同步。

- 2026-12-15 实测（镜像 `b160b72`）：两板同烧 nearby，默认样式 0/0，30 秒实时 RGB
  匹配 **1535/1551 = 98.97%**（前一轮 98.86%，门槛 ≥95%），最长连续不匹配 1，
  帧差最大 1，同帧 RGB 2783/2783 相等，0x1E 保持断开，0x1A Flash 计数不变，errors 无增长。
  证据：`docs/bench/2026-12-15-discovery-final/`。
- 2026-12-15 互动实测：愤怒传播 ✅（远端约 0.8 s 起亮、源板松开约 0.6 s 回落，1 s 超时兜底）；
  摸头回应 WINK ✅；协同充电 ✅（按住头部两板 0→39 蓄力、松开两板释放爆闪；本地显示 `7a5916a` 修复）；
  本地切换 4 s 自动恢复且不改变对板共享样式 ✅；离开恢复 ✅。遥测原始记录：
  `docs/bench/2026-12-15-interactions/interaction_monitor.jsonl`。
- 2026-12-15 样式同步规则（`bdfd3e2`）：发现模式只同步时钟/相位与相同样式；
  本地切换样式只改本板并保持（不再 4 秒回退），对板不变；两板样式相同后自动恢复同帧
  同步（实测 3-2.3 从 pattern 0 切到 pattern 1 后约 1 s 内帧号恢复有效）。配对模式新增
  STYLE 事件把本地样式变更为对端同一共享帧，代码/host 测试通过，未做固定伙伴实板验证。
  证据：`docs/bench/2026-12-15-style-rule/style_monitor.jsonl`。
- 2026-12-15 灯效平滑（`ad25dd6`）：活动叠加层 160 ms 交叉淡入淡出、充电按 100 Hz
  逐帧平滑且改用稳定暖色慢波、释放段平滑并锁存、四档亮度改为 32 帧线性渐变（含 icy
  50 Hz 门控样式）；主机 `test_led_transitions.py` 7 项 + 全套 73 项通过。实板两板
  烧录 `ad25dd6`；3-2.2 采到一次活动叠加层序列 25→234→25，最大帧差 14、无单帧硬切
  （证据 `docs/bench/2026-12-15-led-transitions/`）；3-2.3 本地充电/亮度序列因中途重枚举未采到。
- 已知限制：动态变化大的样式（如 pattern 1/brightness 2）下，约 1–2 ms 帧边界相位抖动
  会使 10 ms RGB 采样匹配率降到 91.5–94.6%（帧差仍 ≤1）；默认 0/0 下稳定 ≥98%。
- 仍未做：固定伙伴连接模式下的互动与 STYLE 实板复测、加密配对/无线工具（保持关闭）。

## 8. 索引

| 文档 | 内容 |
|---|---|
| `docs/FLASH.md` | 烧录流程、ELF 身份、两条工具的成功判据 |
| `docs/PROBES.md` | 探针矩阵、动态序列号规则、单驱动源约束 |
| `docs/BENCH_LOG.md` | 追加式实验日志 |
| `docs/MILESTONES.md` | 里程碑汇总（2026-12-15 BLE 同步/互动/Studio 控灯边界/灯效平滑） |
| `firmware/tools/VCP_SERIAL.md` | 虚拟串口：接线、端点分配、已验证/未验证清单 |
| `docs/ARCHIVE/` | 2026-09-29 ~ 10-04 排障历史（**已归档，不可作为当前结论**） |
## Web 配置器（feat/moepcb-web，仅本地与宿主验证）

[使用说明与验证步骤](../web/README.md)。标准与 nearby VCP 固件 347f55f 支持 WebHID 本地偏好、保存回读和 RAM 关键帧。浏览器传输测试为模拟设备，不替代真板验收；断电恢复需分别验证记忆开与关。双人格镜像在动画初始化前加载记录，因此是否恢复以及未恢复时的默认图案、亮度均在 Panel_Key_ApplySettings 决定，不能仅以记录 CRC 有效判定需要恢复。
