# 当前状态（唯一真相源）

> **本文件是当前状态的唯一真相源。** 任何与本文件冲突的记述都是历史归档或已作废结论。
> 排障历史在 `docs/ARCHIVE/`，**不可作为当前结论引用**。

- 最后更新：2026-10-04
- 变更原因：完成「Horco 基线 → 本探针对照 → 示波器取证 → OpenOCD/pyOCD 烧录」全链路实测，推翻了 2026-10-04 早些时候记录的「pyocd 也不通」结论。

---

## 1. 测试条件

| 项 | 值 |
|---|---|
| 目标 | STM32H750VBT6（`DBGMCU_IDC` DEV_ID `0x450`） |
| 本探针 | `1a86:8019`，serial `0123456789`（固定），接在 target 上 |
| 判决基准探针 | Horco `faed:4873`，serial `88cc9289`（**插拔后会变，用前先 `pyocd list`**） |
| 示波器 | SIGLENT SDS824X HD，`192.168.10.2:5025`（LAN 裸 SCPI），**10x 探头** |
| 工具版本 | pyocd `0.45.1`；OpenOCD `0.12.0-01004-g9ea7f3d64-dirty` |
| SWD 时钟 | 全部测试固定 `100 kHz` |
| 连接模式 | pyocd `-O connect_mode=attach`；OpenOCD `adapter speed 100` |

> 一次只能有一块探针的 SWD 线接在 target 上。详见 `docs/PROBES.md`。

---

## 2. 当前工具能力（2026-10-04 实测）

| 能力 | 判定 | 关键证据 |
|---|---|---|
| pyOCD 读 DPIDR | **PASS 23/23** | 唯一值 `{0x6BA02477}` |
| pyOCD 读 `DBGMCU_IDC(0x5C001000)` | **PASS 23/23** | 唯一值 `{0x20036450}` |
| OpenOCD `init` + target examination | **PASS 5/5** | `ap2`/`cpu0` 双 `examine-end`，8 断点 4 监视点 |
| OpenOCD `program` + `verify` + `reset` | **PASS** | `** Programming Started **` → `** Verified OK **` → `** Resetting Target **` |
| pyOCD 烧录（默认） | **仅校验** | `identical 82944 bytes (81 pages)`，擦除/编程均为 0 |
| pyOCD 烧录（`-e chip`） | **PASS** | `Erased chip, programmed 82944 bytes (81 pages)` |

两条路径均 **0 Error / 0 Warning**。OpenOCD 全程 `serial=0123456789`，未误选 Horco。

### 判定边界（重要）

- **默认 pyocd 的 `identical` 不等于写入成功。** 它表示目标内容已与镜像相同，于是跳过擦除与编程。验证写入能力必须加 `-e chip`。详见 `docs/FLASH.md`。
- 以上均为**目标内容已与镜像一致**这一前提下的结果；首次烧入不同镜像的路径未单独验证。
- 时钟上限（历史上记为「100 kHz 可用、200 kHz 不行」）**本轮未复测**，沿用旧记录前请先实测。

---

## 3. 探针清单

| 探针 | VID:PID | Serial | pyocD | OpenOCD | 备注 |
|---|---|---|---|---|---|
| **本仓库 ReimuMoePCB** | `1a86:8019` | `0123456789`（固定） | ✅ | ✅ | 当前测试对象 |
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

**旧文档「CH2=clk、CH1=dio」已被本次实测推翻**，不要引用。归属必须用周期性/跳变判定，不采信标签。抓取纪律见技能 `sds804xhd-capture`。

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
- 描述符改动全部在 `#ifdef REIMU_CDC_VCP` 内。**主运行镜像
  `cirno_usb_dap_native_runtime.bin` 一个字节都没变**（与 HEAD 对比 sha256 全等），
  VCP 镜像出问题直接烧回它即可。
- 「DAP 不会退化」目前是**推理**：接口 0 仍是 HID、产品字符串 `"CMSIS-DAP"` 未变，
  多出的 CDC 接口 pyocd/OpenOCD 都应忽略。⚠️ pyocd 默认优先选 v2，
  而 v2 之上多了第三个接口 —— **这条路径必须实测，不能引用本行当结论。**

---

## 7. 未解释项（不要下结论）

**曾出现一次 20/20 全 `No ACK`（本探针，pyocd），随后同一台面变成 23/23 全通、OpenOCD 5/5 全通。原因未定位。**

- 该 `0/20` 是**历史暂态，不是当前诊断结论**
- 两轮之间唯一的物理变化是示波器探头接到了 SWD 线上；**未做「拔掉探头」的 A/B**，因此不能断言因果
- 也可能是 SWD 线接触、目标状态等暂态因素
- **不得据此声称固件或硬件存在根因**

下一步（唯一有价值的）：拔掉示波器探头，用同一组命令重跑 20 轮。这是区分「探头接入是决定变量」与「故障从未复现」的唯一实验。

---

## 8. 索引

| 文档 | 内容 |
|---|---|
| `docs/FLASH.md` | 烧录流程、ELF 身份、两条工具的成功判据 |
| `docs/PROBES.md` | 探针矩阵、动态序列号规则、单驱动源约束 |
| `docs/BENCH_LOG.md` | 追加式实验日志 |
| `firmware/tools/VCP_SERIAL.md` | 虚拟串口：接线、端点分配、已验证/未验证清单 |
| `docs/ARCHIVE/` | 2026-09-29 ~ 10-04 排障历史（**已归档，不可作为当前结论**） |