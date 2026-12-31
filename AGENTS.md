# ReimuMoePCB DAPLink

CH32V208WBU6 调试器固件。通过 USB HID 提供 ARM CMSIS-DAP/SWD 探针功能，同时驱动 WS2812 灯效。
`firmware/` 是代码入口，PCB 网表与图案转换脚本在仓库根目录。`reimu` 与 `cirno` 分支对应不同的 WS2812 硬件变体。

---

## 当前状态（先读这里）

> **唯一真相源：[`docs/CURRENT_STATE.md`](docs/CURRENT_STATE.md)。**
> 与它冲突的任何记述都是历史归档或已作废结论。

2026-10-08 实测结论摘要（VCP 镜像，`BENCH_LOG.md` 有原始记录）：

| 项 | 结论 |
|---|---|
| 本探针读 STM32H750 | ✅ DPIDR `0x6BA02477`、`0x5C001000=0x20036450`、M7 r1p1；OpenOCD examination 在 1 kHz 可过但**台面 flaky**（同一天出现过全过/ap2+cpu0 失败/DPIDR 乱码，整块断电恢复；基线同样复现，非 VCP 回归） |
| **SWD 速率** | pyOCD（正确单位）：1/5/10/50/100/1000kHz 下 DP + 寄存器**全过**。OpenOCD：DP 全档可读，examination 只在低速稳。两工具行为不一致，原因未定位，**按工具分别记录、不合并** |
| 虚拟串口 VCP | ✅ 透明桥 10/10 轮回环（64B/轮，115200 8N1），115200→9600→115200 切换不断；PA9 波形 115200 解码正常，空闲 3.31V；H1.2=PA9、H1.4=PA10 经 pinmap 实测确认（125Hz/250Hz） |
| VCP 的 DAP | ✅ 无退化（DPIDR + `0x5C001000` 与基线一致） |
| OpenOCD 烧录 | ⏳ 2026-10-04 PASS，本轮未复测 |
| pyOCD 烧录 | ⏳ 2026-10-04 PASS（`-e chip`），本轮未复测 |
| 示波器通道归属 | **C1 = SWCLK，C2 = SWDIO**（实测；旧文档「CH2=clk」已推翻；10-08 在 C3/C4 上复现一致） |
| 未解释项 | OpenOCD/pyOCD 速率行为不一致；OpenOCD examination 台面 flaky；历史一次 20/20 全 `No ACK`。**均不得声称根因** |

⚠️ **分支状态**：DMA 串口桥（`uart_dma.c`、DMA 自检、line-coding 修复）只在**未合并分支 `vcp-dma-refactor`**（17 commits ahead of cirno）上，
本分支 `cirno` 的 `uart_bridge.c` 仍是 TXE 中断版。**上面 VCP 硬件验收用的是分支镜像**，
合 branch 前不要声称 cirno 自带 DMA 桥。分支是否合并由用户定。

⚠️ **历史文档里的「本探针读不出目标」「openocd 过不了 examination」均已被推翻** ——
但 OpenOCD 仍要加一条：**完整 examination 的前提是 `adapter speed 1`**，高速率会得到
`cannot read IDR` / examination 失败，看起来像探针坏了。（pyOCD 用 `-f 1kHz` 起步即可，
高速率另见速率表。2026-10-08 之前文档里的 pyocd `-f 1` 实际跑的是 1Hz，已修正。）
排障叙事已清理（当前结论只看 [`docs/CURRENT_STATE.md`](docs/CURRENT_STATE.md) 与 [`docs/BENCH_LOG.md`](docs/BENCH_LOG.md)）。

### 文档索引

| 文档 | 内容 |
|---|---|
| [`docs/CURRENT_STATE.md`](docs/CURRENT_STATE.md) | **当前唯一真相源** |
| [`docs/FLASH.md`](docs/FLASH.md) | 烧录流程、ELF 身份、成功判据 |
| [`docs/PROBES.md`](docs/PROBES.md) | 探针矩阵、动态序列号规则 |
| [`docs/BENCH_LOG.md`](docs/BENCH_LOG.md) | 追加式实验日志 |
| [`.specs/2026-12-31-cirno-bootloader-bringup.md`](.specs/2026-12-31-cirno-bootloader-bringup.md) | Bootloader / USB+BLE OTA 上机验收结论 |
| [`firmware/tools/`](firmware/tools/) | `ota_flash.py`（**USB/BLE OTA**）、`MIDI_MODE.md`（**USB-MIDI 镜像**）、`SWD_SELFTEST.md`、`TOUCH_SELFTEST.md`、`TOUCH_TELEMETRY.md`、`CROSSCHECK.md`、`H1_PINMAP.md`；`check_moepcb_ref.py` |

---

## 固件构建

**统一入口是 `firmware/build.sh`。** 一次建出全部出货镜像、跑完验证，再删掉 `build/` 里其余产物：

```bash
./firmware/build.sh                 # 建三个镜像 + 验证 + 清理
./firmware/build.sh --no-prune      # 只建不清理
./firmware/build.sh --prune-only    # 只清理
```

它自动挑工具链（有 `riscv-none-embed-` 就用它，否则用 PlatformIO 的 `riscv32-esp-elf-`），
`PATTERN=` / `BRIGHTNESS=` / `TOUCH_*` 照常透传。**出货的镜像只有三个：**

| 产物 | 内容 |
|---|---|
| `build/cirno_usb_dap_native_runtime_vcp.bin` | 探针（CMSIS-DAP v1+v2）+ CDC 虚拟串口 + 灯效 + 触摸 |
| `build/cirno_lights_touch.bin` | 纯灯效 + 触摸，不枚举 USB |
| `build/cirno_lights_touch_hsi.bin` | 同上，改用内部 HSI 产生 96 MHz（X1 可疑时） |

自检 / 诊断 / 实验镜像**不留在 `build/`**：它们仍可用下面的 make target 随时重建，但脚本会把
非出货产物删掉，避免台面上残留一个旧 `.bin` 被误烧。

SDK 必须使用固定 revision `baef0054588f4826548429ff4e7a9257d752ef2f`（[openwch/ch32v20x](https://github.com/openwch/ch32v20x)）：

```bash
git clone https://github.com/openwch/ch32v20x vendor/ch32v20x
git -C vendor/ch32v20x checkout baef0054588f4826548429ff4e7a9257d752ef2f
```

单个 target 仍可直接 make（⚠️ 这些产物会被 `build.sh` 的清理步骤删掉）：

```bash
TC=/home/Sighthesia/.platformio/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf-
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=$TC <target>
```

出货镜像的 target（`build.sh` 建的就是这三个）：

- `usb-dap-native-runtime-vcp` —— 探针（CMSIS-DAP v1+v2）+ CDC-ACM 虚拟串口 + 灯效 + 触摸，桥 USART1，见「虚拟串口」节
- `lights-touch` —— **纯灯效 + 触摸，无 USB / 无 DAP / 无 SWD**，产物 `build/cirno_lights_touch.bin`；
  灯效与触摸语义和运行镜像一致，`PATTERN=`/`BRIGHTNESS=` 照旧可用，
  背光极性反了加 `LIGHTS_TOUCH_BACKLIGHT_HIGH=1`；不枚举 USB，重新烧录仍走 wchisp 的 `4348:55e0`
- `lights-touch-hsi` —— 同上，改用内部 HSI 产生 96 MHz，**不依赖 32 MHz 晶振 X1**

诊断 / 自检 target（⚠️ **产物会被 `build.sh` 清掉**，需要时现编现烧）：
`check`（静态检查 + 灯效文档对参考库的漂移闸门，`build.sh` 会先跑它）、
`usb-dap-native-runtime`（出货镜像去掉第三个接口，台面对照用）、
`usb-dap-native-runtime-observe`（VCP 镜像 + **对端扫描**（Central 角色），读数见 `BLE_DIAG.md` 0x16 节；
Observer 角色已被库否决 `0x18`，勿回退；共存已上机 7/7 PASS，扫描不受 NUS 连接影响）、
`usb-dap-native-runtime-ble-central`（**Central 角色**：扫描 NUS UUID + `MoEPCB` 名、连接、
发现服务/特征/CCCD，跑板间 HELLO/心跳/WINK；与出货 VCP 镜像配对。读数
`ble_diag_read.py --central/--peer/--wink`，上机结果见 `docs/CURRENT_STATE.md` §7.5）、
`usb-dap-native-runtime-midi`（**USB-MIDI 单人格镜像**，产物 `build/cirno_usb_dap_native_runtime_midi.bin`：
接口 1 的 CMSIS-DAP v2 换成 AudioControl + MIDIStreaming，收 Note On 点亮一颗随机 LED；
DAP v1(HID)、CDC 虚拟串口、BLE、灯效、触摸全不变。⚠️ **这个镜像里没有 DAP v2，
所以 OpenOCD 用不了**（它的 cmsis-dap 驱动要厂商 bulk 接口），pyOCD 自动回落到 HID v1。
不进 `build.sh` 出货清单；验证见 `firmware/tools/MIDI_MODE.md`）、
`usb-dap-native-runtime-dual`（**两套人格 + 运行时切换**，产物 `build/cirno_usb_dap_native_runtime_dual.bin`：
VCP 镜像加 `usb_midi.c`，面板键 ≥3 s 在 DAP v2 与 USB-MIDI 之间切，切换会**重新枚举**。
详见下面「USB 人格切换」节。不进 `build.sh` 出货清单）、
`daplink` / `usb-dap-native` / `usb-hid-probe`、
`swd-selftest` / `swd-selftest-reimu`（SWD 上电自检，PB13/PB15 与 PA5/PA7 两版）、
`touch-selftest` / `touch-selftest-baseline`（触摸阈值 / 基线自检）、
`touch-selftest-pads`（逐路轮播，按一处时三路各自的峰值可读）、
`touch-telemetry`（**触摸数值走 CDC 串口**，`build/cirno_touch_telemetry.bin`，读数用
`firmware/tools/touch_telemetry.py`，见 `firmware/tools/TOUCH_TELEMETRY.md`；
USB 描述符与运行镜像同一套，只是不服务 DAP）、
`check-ble-irq`（对已构建的 BLE 镜像跑向量表 `mret` 闸门，见下）。

> ⚠️ **中断入口必须自己 `mret`。** 本工具链忽略 WCH 的
> `interrupt("WCH-Interrupt-fast")` 属性（只报 `'interrupt' attribute directive ignored`），
> 于是 vendor 的 `void BB_IRQHandler(void){ BB_IRQLibHandler(); }` 变成**裸尾跳**，
> 而 `BB_IRQLibHandler` 是普通 C 函数、以 `ret` 返回 —— 第一次基带中断就把陷阱帧留在栈上，
> 板子随即死掉（详见 `docs/BENCH_LOG.md` 2026-10-18 节）。
> 正确形态见 `firmware/dap/moepcb_ble_irq.c`：裸汇编存 GPR → `call` 库处理函数 → 恢复 → `mret`。
> 每个 BLE 镜像规则都会自动跑 `firmware/tools/check_irq_mret.py`，改动向量入口后用
> `make check-ble-irq` 复核。

变量：`SWDPINS=cirno|reimu`（默认 `cirno`，实测通的那对）、`PATTERN=0..6`（上电灯效，6 = STAR-B）、`BRIGHTNESS=0..3`（默认 1）。

`Makefile` 已强制定义 `CH32V20x_D8W`；**不要删该宏**，否则按 D6 芯片编译。
烧录：`wchisp flash firmware/build/cirno_usb_dap_native_runtime_vcp.bin`（先让芯片进 `4348:55e0`）。

链接后检查 `.data` 的 flash load address 4 字节对齐：
`rg '^\.data\s+0x.*load address' firmware/build/*.map`。`firmware/Link.ld` 已收编 `.sdata2/.sbss2` 并保留对齐断言。

---

## 常用测试命令

**每轮开测前先查残留进程**（上一条工具留下的进程会污染整批测量），序列号**现场取**、不要写死 Horco：

```bash
ps -eo pid,comm,args | grep -Ei "openocd|pyocd" | grep -v grep   # 必须为空
pyocd list
SERIAL=$(pyocd list | awk '/wch\.cn/ {for(i=1;i<=NF;i++) if($i=="DAPLink"){print $(i+1); exit}}')
# 产品串是 "Cirno DAPLink"（含空格），按最后一个词 DAPLink 定位，再取其后一字段；
# UID 无序列号后由端口推导，换口就变，每次现取；单探针可省略 -u
```

只读读目标（attach，不 halt）—— ⚠️ **pyocd 必须 `-f 1kHz`（单位 Hz，`-f 1` 是 1Hz，会超时）**：

```bash
# ⚠️ OpenOCD 只有 1 kHz 能完整跑通；高速率会报 cannot read IDR / examination 失败。
# （pyOCD 不受此限：-f 1kHz..1000kHz 下 DP + read32 全过，见 CURRENT_STATE 速率表。）
timeout -k 10 90 pyocd cmd -u $SERIAL -t stm32h750xx -f 1kHz -M attach -c "readdp 0x00"
# 2026-10-08 已验证：`-f 1kHz` 下 `readdp 0x00` = 0x6ba02477，
# `read32 0x5C001000` = 0x20036450。旧结论「pyocd 读不了寄存器」是用错单位（1Hz/10Hz）测出来的，已作废。
# 要读那个寄存器也可以用下面的 OpenOCD 命令。
```

OpenOCD `init` / examination / 寄存器读 —— ⚠️ **必须 `adapter speed 1`**：

```bash
timeout -k 5 90 openocd -d4 -s /usr/share/openocd/scripts \
  -f interface/cmsis-dap.cfg -c "cmsis_dap_vid_pid 0x1a86 0x8019" \
  -c "transport select swd" -f target/stm32h7x.cfg -c "adapter speed 1" \
  -c "gdb_port disabled" -c "tcl_port disabled" -c "telnet_port disabled" \
  -c "init" -c "mdw 0x5C001000" -c "shutdown"
# 期望：SWD DPIDR 0x6ba02477 / Cortex-M7 r1p1 / 0x5c001000: 20036450
```

**速率扫描**（OpenOCD，排查 SWD 问题时先跑这个定位阈值）：

```bash
for SPEED in 1 5 10 50 100 1000; do
  timeout -k 5 45 openocd -s /usr/share/openocd/scripts \
    -f interface/cmsis-dap.cfg -c "cmsis_dap_vid_pid 0x1a86 0x8019" \
    -c "transport select swd" -f target/stm32h7x.cfg -c "adapter speed $SPEED" \
    -c "gdb_port disabled" -c "tcl_port disabled" -c "telnet_port disabled" \
    -c "init" -c "shutdown" 2>&1 | grep -E "DPIDR|examination failed"
done
```

**速率扫描**（pyOCD，注意单位 Hz，`-f` 后必须带 `kHz` 后缀）：

```bash
for SPEED in 1kHz 5kHz 10kHz 50kHz 100kHz 1000kHz; do
  echo "=== $SPEED ==="
  timeout -k 10 60 pyocd cmd -u $SERIAL -t stm32h750xx -f $SPEED -M attach \
    -c "readdp 0x00" -c "read32 0x5C001000" 2>&1 | grep -E 'DP register|5c001000|Error|Timeout' | head -3
done
```

烧录见 [`docs/FLASH.md`](docs/FLASH.md)。**pyOCD 默认的 `identical` 表示跳过写入，测写入能力要加 `-e chip`。**
无主机自检：`swd-selftest` / `touch-selftest`，判读步骤见 `firmware/tools/` 下对应 md。

---

## 目录结构

| 路径 | 内容 |
|---|---|
| `firmware/dap/` | WCH USBFS/HID 驱动、DAP 传输适配层、WS2812、触摸、背光、PB8 按键（`key_input.c`）；`led_animation.c/.h` 是共享灯效层 |
| `firmware/cmsis_dap/` | CMSIS-DAP 核心与本板 `DAP_config.h` |
| `firmware/tools/` | hidraw 探测、SWD 波形触发与解码脚本 + 自检文档 |
| `firmware/build/` | Make 产物 `.bin/.hex/.elf/.map`，**不要手工编辑** |
| `.agents/skills/`、`docs/` | 项目内技能；当前状态/烧录/探针/日志/归档 |
| `Netlist_ReimuMoePCB_..._2026-09-23.txt` / `Netlist_CirnoMoePCB_..._2026-09-27.txt` | `reimu` / `cirno` 分支引脚事实来源，旧网表不要覆盖它们 |

`firmware/main.c` 仅保留 LED-only 诊断入口，**不是运行态入口**。

### cirno 分支硬件事实

- 板上只有 **6 颗** WS2812（`LED3~LED8`），串联顺序 `LED6 → LED7 → LED8 → LED5 → LED4 → LED3`；物理顺序沿板顺时针为左下→左侧→左上→右上→右侧→右下，动画周期从第 4 颗（`LED5`，右上角）起算，逻辑索引相对物理索引旋转 3 位
- 灯带数据线实测接 **PA2**（网表 `DI` 标 PA13/U2.48，与实物不一致，**以实测为准**）
- 触摸：PA4(裙) / PC4(胸) / PC5(头)，各串 1kΩ 接裸铜箔。`PC2/PC3` 在 cirno 网表里是单脚空网络
- 背光单色 LED 在 **PA6**，极性靠 `touch-selftest` 实测（亮在 `Set(1)` 段就加 `-DCIRNO_BACKLIGHT_ACTIVE_HIGH=1`）
- `TOUCH_THRESHOLD` 是**全固件唯一必须上机实测才能定的数**，不要靠推理改默认值
- 触摸语义：头=上升沿切亮度档、胸=电平持续 angry、裙=上升沿先 `acknowledge()` 再切图案。**服务在主循环调用，绝不放中断**（ADC 转换阻塞）
- **触摸锁定（PB8 物理按键）**：短按一下 → 三路焊盘动作全部静音；再短按一下 → 恢复。
  锁定期间**照常** `Touch_Input_Poll()`（基线跟踪/stuck re-anchor 不能停，否则解锁瞬间用旧基线会误触发），
  只挡掉三个动作；胸的 angry 是电平，锁定那一刻显式 `SetAngry(0)`，免得亮着又解不掉。
  判定入口是 `Touch_Input_SetLocked()/Locked()/ToggleLock()`（`touch_input.c`），按键驱动是 `key_input.c`。
  视觉：锁定期间 PA6 背光常亮（`LED_Animation_SetLocked()`，在 `RenderFrame()` 里和 angry 取或），
  每次翻转再打一次 `LED_Animation_Acknowledge()`。**不做多击**。
- **面板键 = 短按锁定 + 长按菜单**（`firmware/dap/panel_key.c`，各镜像共用）：

  | 操作 | 效果 |
  |---|---|
  | 短按（菜单未开） | 切触摸锁定（原行为，保留） |
  | 长按 ≥ 1.5 s | **开菜单**；菜单已开时再长按＝退出 |
  | 短按（菜单已开） | 光标移到下一项（等双击窗口过后才生效） |
  | 双击（菜单已开） | 切当前项开关 |

  菜单四项，一项一颗灯（LED0..LED3）：

  | LED | 项 | 语义 |
  |---|---|---|
  | 0 | 断电记忆 | 总开关；关掉时其余项仍即时生效但上电不恢复 |
  | 1 | 蓝牙广播 | 只停广播，不拆 BLE 栈 |
  | 2 | USB 人格 | DAP v2 ⇄ USB-MIDI（会重新枚举） |
  | 3 | 触摸锁定 | 焊盘静音 |

  显示：**所有项常亮**（关掉的项也亮，否则菜单会“少一项”），**颜色表示开/关**
  （绿=开、红=关），**光标那颗最亮**。菜单打开时图案冻结（`AdvancePattern()` 不跑），
  否则读完菜单会跳到几秒后的图案状态。`LED_Animation_SetMenu()` 推状态，
  优先级低于 `Acknowledge()`、高于 activity 与图案。

  - **单击 vs 双击**：单击移光标、双击提交，不能反过来——单击若直接切换，
    每次移动光标都会顺带改动要移到的项。代价是单击必须等 `PANEL_KEY_DOUBLE_MS`（默认 600 ms）
    窗口过期才能生效，即光标移动滞后松手约 600 ms。双击不滞后（第二下的松手即判定），
    所以延迟只落在没有时限的手势上。
  - **判定在松开时做**，不在按下时做：按时长分级必须知道按了多久，按下即触发会让"想长按"先被当成短按。
  - 时长是 `LED_Animation_Millis()` 毫秒（轮询时基，会被 ADC 阻塞吃 tick），**不是墙上时间**，
    实测按住比秒表略短，**不能当精确定时器用**。
  - `lights_touch` / `_hsi` 由 `-DPANEL_KEY_NO_RADIO` 编译掉蓝牙与 USB 两项的**实际动作**
    （菜单项仍显示、仍翻存储位，但调用被 guard 掉）：承认一个不存在的开关是骗人的。
  - ⚠️ 旧的 `panel_key_ble.c` / `panel_key_midi.c` 弱/强符号机制**已删除**。菜单直接调
    `MoEPCB_BleWchSetAdvertising()` 与 `USB_Personality_Set()`，用 `PANEL_KEY_HAS_RADIO`
    编译期 guard。再引入一层钩子来问同一个问题，就是两者最终不一致的途径。

- **断电记忆**（`firmware/dap/config_store.c`，4 项设置 + 图案/亮度）：

  | 项 | 说明 |
  |---|---|
  | 存放位置 | CodeFlash 最后一页 **`0x0803F000`**（24 字节记录） |
  | 地址窗口 | ⚠️ 必须是 **`0x0800_0000` 别名段**。`FLASH->ADDR` 不接受 0 基地址，写进去**不报错**但什么也不发生 |
  | 完整性 | magic + version + size + CRC-32（覆盖 `sizeof()` 整块） |
  | 掉电写坏 | CRC 不匹配 → 当作“没有记录”，回默认值 |
  | 记忆开关关掉 | **两个方向都写**。只在 `remember_enabled` 为真时写，会让“关掉记忆”这个动作永远存不住 → 开关关不掉（踩过一次） |
  | 触摸改图案/亮度 | `panel_key.c` **轮询**动画层的值（触摸直接调 `LED_Animation_*`，不知道 panel_key 存在）。写入延迟 `PANEL_KEY_SAVE_DELAY_MS`（1.5 s），连按 4 档亮度只写一次 |
  | ⚠️ padding | `cirno_config_t` 在 `reserved` 前有 2 字节编译器填充，CRC 覆盖 `sizeof()`。`Config_Store_Defaults()` **必须整块清零**，否则填充是栈垃圾 → 每次 CRC 不同 → “内容相同就跳过”永不成立（踩过一次） |
  | ⚠️ 中断 | 擦写期间**必须关中断**（`Config_IrqMask/Restore`，走 PFIC `IENR`/`IRER`）。BLE 中断向量与库代码都在被擦的 flash 里；WCH IAP 例程同样这么做。**不要用 mstatus**（WS2812 踩过） |
  | ⚠️ 状态码 | `FLASH_Status` **从 1 开始**：`1=BUSY 2=ERROR_PG 3=ERROR_WRP 4=COMPLETE 5=TIMEOUT`。**`4` 是成功**，按 0 基读表会把它当 TIMEOUT，据此排查会追一个不存在的故障（踩过一次） |

  诊断：厂商命令 **`0x17`** 读原始页、**`0x18`** 强制擦写并回报两个状态码、**`0x19`** 读
  `FLASH->STATR/CTLR`；主机侧 `firmware/tools/config_diag.py`（`--write`）。

- **固件版本自报**：`DAP_FW_VER` = `build/fw_version.h` 里的 git commit（生成 header，**不是 `-D`**——
  make 不追踪 `CPPFLAGS`，`-D` 会在 checkout 后静默保留旧 commit）。主机侧
  `python3 firmware/tools/fw_version.py [--expect HEAD]`。**每次烧录后先跑它确认板上跑的是哪个构建**：
  本仓库出过“烧录 Verify OK 但板上仍是老镜像”的情况，白白排查了一轮不存在的 bug。

- 各镜像主循环写法一致：- 各镜像主循环写法一致：`Key_Input_Service(); Panel_Key_Service();`（dual 镜像在其后多一行
  `USB_Personality_Service()`）—— 后者自己问
  `Key_Input_Pressed()/Released()` 并执行动作，所以主循环只有一次调用、不可能把顺序搞错；
  它仍排在 `Touch_Input_Service()` 之前（锁定的那一下不能同时点到焊盘）。
  ⚠️ `Key_Input_Pressed()` / `Key_Input_Released()` 都是**读后即清**的一次性边沿，不是"保持到下一次 Service"的标志位。
  主循环比 20 ms 服务周期快几个数量级，标志位会被每圈迭代各消费一次——实测一次按压报了 10000 次，
  锁定无限翻转，按键看起来完全失效。`firmware/tools/test_key_input.py` 用宿主 gcc + stub 头部
  编译真实的 `key_input.c` 守这条（把实现改回去它会失败），`python3 -m unittest firmware/tools/test_key_input.py`；
  `firmware/tools/test_panel_key.py` 用同样方式编 `key_input.c` + `panel_key.c` 守三档边界和"一次手势只触发一次"
  （两个方向都试过会失败：把边沿泄漏一圈 → 190000 次翻转；不加跨档锁存 → 840000 次闪烁）。
- **按键：PB8，高电平有效，已上机实测**（2026-10-28）。两轮测量定死了这两件事：
  一个以不同频率分别驱动 PB8/PB9 的镜像，在按键网络上出现的方波频率与 PB8 一致 → **按键在 PB8 网络**；
  跑该方波时**按住按键，波形变成恒定 3.3 V** → 按键把网络拉到电源、`R25`(10 kΩ→GND) 负责松开时拉低 →
  **高电平有效**。`key_input.c` 用 `GPIO_Mode_IPD` + 读 `Bit_SET` 为按下。
  ⚠️ **原有实现的极性是反的，这才是"按键无效"的真正原因**，不是灵敏度也不是引脚错：
  内部上拉(~40 kΩ) 对 外部 10 kΩ 下拉，松开时引脚约 0.66 V → 读低 → 低有效逻辑判定"按下"并锁存，
  于是上电即"按住"，真实按下反而被当成松开。改法见 `KEY_INPUT_ACTIVE_HIGH`（默认 1，
  按下接 GND 的板子用 `-DKEY_INPUT_ACTIVE_HIGH=0`）。
  两条被实测否定的旧结论，写下来避免重踩：
  - **数据手册注 6（PB8 与 BOOT0 合封时输入功能禁用）不适用于本板**。那条针对 QFN28 的
    `CH32V208GBU6`（两功能物理共用一脚）；本板是 QFN68，`U2.63`(BOOT0)/`U2.64`(PB8) 是两个独立引脚
    用铜连成同一网络，读 PB8 正常。
  - **运行中按按键不会进 bootloader**：BOOT0 只在复位时采样。只有"上电瞬间按住"才会进
    `4348:55e0`——那是这颗键的原有用途（`U9` 接 3V3、`R25` 下拉），不是故障。
  - 网表里的 `U7`/`KEY2`(`U2.65`=PB9) 是**另一颗**按键（另一端接 GND、低有效），本板未装或未使用。
    网表与实物不一致的原因未知，以实测为准。
- **头部触摸是负向响应的**（2026-10-25 实测，`docs/BENCH_LOG.md`）：重按 delta 稳定在
  −200~−290，轻按才落在正向一侧。所以头部判定用 `|delta|`
  （`TOUCH_POLARITY_HEAD=TOUCH_POLARITY_EITHER`），阈值 80、释放 60，
  窗口 `ADC_SampleTime_239Cycles5` + 800 充电循环——这些已是源码默认值。
  胸/裙仍是正向（轻按胸就有 +1123），阈值 200 不变。
  静止噪声 σ 只有 0.3~4.5 counts（头最差），**"头部难触发"不要再当成灵敏度问题**；
  再遇到触摸异常先用 `touch-telemetry` 读数，不要靠数灯条（灯条只显示 |delta|，看不到符号）。
- **重按胸的边界情况（未修，按设计接受）**：裙对重按胸的响应（+1645）大于胸本身（+1436），
  仲裁（领先 1.5 倍）会在**起手那一下**判成整手干扰，这一下什么都不触发。
  已经起手的不会丢：`touch_active` 是锁存的，胸的 angry 走电平
  （`LED_Animation_SetAngry(touch_active[CHEST])`），轻按起手后再加重照常保持。
  所以症状只会是"重按起手没反应"，不是"angry 中途掉"（此条为代码推理，未单独上机验证）。
- 触摸仲裁：一次轮询只有**领先**的那一路能触发（领先量 ≥ `TOUCH_DOMINANCE_NUM/DEN`，默认 3/2）。
  旧规则是「两路及以上过阈值就全部不作数」，按住头部时若把胸部也顶过线，头部会完全收不到——
  这就是「头部改亮度很难触发」的代码侧原因（未上机确认的那部分见下）。
  `lights-touch` 镜像可用 `TOUCH_THRESHOLD=` / `TOUCH_THRESHOLD_SKIRT|CHEST|HEAD=` 单独调阈值，
  用 `TOUCH_DOMINANCE_NUM=1 TOUCH_DOMINANCE_DEN=1` 可关掉领先量要求（只让最大那路触发）。
  ⚠️ 这些是构建期变量，改了要 `rm build/cirno_lights_touch.elf` 再编，make 不会因为变量变化重编。

### H1 排针（2×6，据 `Netlist_CirnoMoePCB_..._2026-09-27.txt`）

| 针 | 网络 | 针 | 网络 |
|---|---|---|---|
| 1 | 5V（经 F2） | 7 | **CLK_O** ← SWCLK |
| 2 | R6→PA9 | 8 | R13→PC10 |
| 3 | 3V3（经 F4） | 9 | **DIO_O** ← SWDIO |
| 4 | R7→PA10 | 10 | R15→PC11 |
| 5 | GND | 11 | R14→DIR_O（PA3，nRESET 通路） |
| 6 | R11→PA8 | 12 | GND |

2/4/6/8/10/11 是 GPIO，**别把目标电源接到这些针上**。目标供电用 1（5V）或 3（3V3），共地用 5 或 12。
`h1-pinmap` 镜像（`make h1-pinmap`）已把 2/4 号针实测为 PA9=125Hz / PA10=250Hz；
烧它之前**先拆 TX-RX 短接**（它把两脚都配成推挽输出，短接会打架）。

### SWD 引脚

两套网表给出不同引脚，**实测判决：PB13（SWCLK）/ PB15（SWDIO）是本板的**，`DAP_config.h` 默认已按此设置；
`-DSWD_PINS_REIMU` 保留给 reimu 分支（PA5/PA7，在本板接不到任何东西）。
`DAP_config.h` 里 SWDIO 方向切换必须按引脚号选 `CFGLR`/`CFGHR`（0-7 在 `CFGLR`，8-15 在 `CFGHR`）。

---

## USB 与 DAP 注意事项

- 运行态设备是 **2 接口复合设备**，两条路都通到同一个 `DAP_ExecuteCommand()`：
  接口 0 = HID `0x03`（OUT `0x01` / IN `0x82`，CMSIS-DAP v1）；接口 1 = 厂商类 `0xFF`（OUT `0x03` / IN `0x84`，**CMSIS-DAP v2**，接口名字符串 `"CMSIS-DAP v2"`）。
  只有 `usb-dap-native-runtime-vcp` 镜像额外带接口 2/3（CDC-ACM，`CirnoMoePCB`），见 [`firmware/tools/VCP_SERIAL.md`](firmware/tools/VCP_SERIAL.md)。
  **主运行镜像不含第三个接口，加它必须用 `-DREIMU_CDC_VCP` 且只能出独立 target。**

- **线格式是裸 DAP 命令/应答，没有 4 字节头。** 加头会主动坏事（pyocd 默认优先选 v2）。
- **一次 USB 包 = 一条 DAP 命令。** 主机先问 `DAP_Info(0x04)` 拿包长然后绝不超。
- 描述符改动全部在 `#ifdef REIMU_DAP_V2` 里，只由 runtime 镜像打开；其余 target 的描述符逐字节不变。Windows 上 v2 接口（MI_01，`CMSIS-DAP v2`）报代码 28 是预期行为，需用 Zadig 绑 WinUSB（只绑这一个接口，别碰 CDC 串口；本仓库未提供 INF）。CDC 虚拟串口（MI_02/03）走系统 `usbser.sys` 自动认出，显示为`端口(COM和LPT)`下的 COM 口；若刚插上没出现，等驱动装完或重插一次（2026-10-09 实测：v2 报 28 同时串口正常出现）。
- Linux 上 hidraw 写入必须是 **65 字节** `[0x00, 64-byte DAP packet]`，不要直接写 64 字节；首次访问若无权限运行 `sudo firmware/tools/enable_dap_access.sh`。
- **不要并发运行多个 hidraw 客户端**，响应会互相错位。USB 重插后等 hidraw 节点重建再测。
- **一次只能接一块探针**的 SWD 线，两块并联会给出假 `0b111` 且不报错。见 [`docs/PROBES.md`](docs/PROBES.md)。

### 蓝牙广播开关（面板键长按 ≥1.5 s）

`MoEPCB_BleWchSetAdvertising(on)` / `MoEPCB_BleWchAdvertisingEnabled()`
（`firmware/dap/moepcb_ble_wch_runtime.c`，只在 `-DMOEPCB_BLE_RUNTIME` 的 TU 里）驱动面板键那一档。

- **只停广播，不拆 BLE 栈**：`BLE_LibInit()`、TMOS 定时器、基带中断都继续跑，
  板子变成"扫不到、连不上"，但**电流不归零**。不要把它理解成"彻底关蓝牙"，也不要用功耗判它生没生效。
  不拆栈是刻意的：重新进一次启动流程是本固件最脆的一段（`docs/BENCH_LOG.md`），
  回来还要重建 GATT 库和设备名。
- **关的时候先断链再关广播**（`GAPRole_TerminateLink()` → `GAPROLE_ADVERT_ENABLED = 0`）：
  只关广播不动连接的话，界面说"关了"而链路还挂着，看起来就是开关没用。
- **用户意图记在 `adv_user_enabled` 里，且断连后重开广播受它门控**。WCH V1.4 例程在
  `GAP_LINK_TERMINATED_EVENT` 里无条件重开广播（栈自己不会重开），这段**保留**——
  但只在用户没关过时才执行。删掉它：从没碰过开关的人第一次断连就永远消失；
  不门控它：用户关掉广播后丢一次连接，广播自己回来了，开关等于没用。
  不随复位保持：重新上电=广播开。
- 失败不翻转状态：`GAPRole_SetParameter()` 被拒时返回 -1，意图与栈都不动，遥测记 `0x16`。
- **遥测**：用户关掉后 `0x12` 的 stage 是 **`0x15 ADV_USER_OFF`**（不是 `0x07`），
  这是唯一一个"用户动作"而非启动步骤的码，回开时回到 `0x14 STARTED`。详见
  [`firmware/tools/BLE_DIAG.md`](firmware/tools/BLE_DIAG.md)。
- 反馈只走背光：**1 闪=开、2 闪=关、4 闪=栈拒绝**（`Panel_Key_AnnounceBlink()`，`panel_key.c` 里的排队闪烁）。
  注意长按本身在跨过 1.5 s 时已经闪了一次，松手后的那一串才是动作反馈。
- 宿主回归：`python3 -m unittest firmware/tools/test_panel_key_ble.py`
  —— `stub` 掉 `GAPRole_SetParameter()`/`GAPRole_TerminateLink()`，直接驱动真实的
  `ble_state_changed()`，守「关掉后断连仍是关」和「没关过则断连后重开」两个方向，
  以及"断链先于关广播"的调用顺序。
- **未上机**：空中是否真的安静、重开广播的延迟、`GAPRole_TerminateLink()` 在主循环里被拒的可能性，
  都还没有实测。

### USB 人格切换（面板键长按 ≥3 s，仅 `usb-dap-native-runtime-dual`）

DAP v2 与 USB-MIDI 抢同一对端点（EP3 OUT / EP4 IN），EP0~EP7 一个不多，**两种人格互斥**。
用户已确认：**用 MIDI 的时候不需要探针**，所以这两者是"换一种设备"，不是"同时具备"。

```bash
make -C firmware usb-dap-native-runtime-dual
wchisp flash firmware/build/cirno_usb_dap_native_runtime_dual.bin   # 先让芯片进 4348:55e0
```

| 按住时长 | 动作 | 背光反馈 |
|---|---|---|
| 短按（菜单未开） | 触摸锁定 | 锁定状态常亮 |
| 长按 ≥ 1.5 s | 开/关菜单 | 一次闪（确认） |
| 短按 / 双击（菜单内） | 移光标 / 切当前项 | 光标那颗最亮，颜色=开关 |

> 旧的三档（1.5 s 蓝牙、3 s 人格）已被菜单取代，见上文「面板键 = 短按锁定 + 长按菜单」。

**切换 = 重新枚举。** 设备会消失再出现（同一 VID:PID `1a86:8019`），代价必须提前知道：

- 主机侧一切会话全断：pyOCD/OpenOCD 会话、开着的 `/dev/ttyACM*`、开着的 MIDI 端口。
- **v1 与串口在两种人格下都在**：CMSIS-DAP v1（HID，EP1/EP2）和 CDC 虚拟串口（EP5/6/7）随人格切换
  一起重枚举，但都会回来。pyOCD 在 MIDI 人格下自动回落到 HID v1 继续能用；**OpenOCD 不行**
  （它要厂商 bulk 接口），要在 DAP v2 人格下调试。
- **Windows**：切到 MIDI 时 MI_01 位置变成 Audio/MIDIStreaming，**切回 DAP v2 后可能要重新用
  Zadig 绑 WinUSB**（系统不会记住另一个配置下的绑定）。MIDI 类本身走系统驱动，不需要 Zadig。
- 人格不落盘：重新上电永远回到 DAP v2。

实现要点（改这块前先读）：

- `firmware/dap/usb_personality.c/.h` 是唯一状态持有者。`USB_Personality_Set()` **只记录请求**，
  真正断开/重开在 `USB_Personality_Service()`（主循环，紧跟 `Panel_Key_Service()`）里做。
- **D+ 断开边沿**：`USBFS_Device_Init(DISABLE)` 只是让 `bUC_DEV_PU_EN` 归零（上拉没了），
  之后必须把 `UDEV_CTRL` 写成 `PORT_EN`（即 `PD_DIS`=0，**下拉使能**：这个位是反极性）并保持 ~5 ms，
  再 `Init(ENABLE)`。SDK 里 `UD_PD_DIS | UD_PORT_EN` 那一行是"上下拉就位"，**不是**拔插动作。
  细节与 USB 2.0 的去抖数字写在 `usb_personality.c` 文件头。
- 人格切换期间 `USBFS_IRQHandler_C()` 清中断标志后直接返回（`uUSB_Quiescing`）：
  切换窗口里到达的包既不会被排队，也不会在寄存器被重建时继续跑。EP3 分派按人格字节走，
  **不用函数指针**（理由写在分派处）。
- **两块配置描述符**：`MyCfgDescrDapV2`(130) / `MyCfgDescrMidi`(195)，与 `vcp`/`midi` 两个单人格
  镜像逐字节相同（同一份宏）。`MyCfgDescr` 在这个镜像里只是"启动人格的数组"的别名，
  运行态一律经 `USB_Descriptor_Config()` / `USB_Descriptor_ConfigLen()`。
- 字符串索引 4 有两种含义（"CMSIS-DAP v2" / "Cirno MIDI"），按人格取。
- 闸门：`python3 firmware/tools/check_cfg_desc.py build/cirno_usb_dap_native_runtime_dual.elf`
  —— **两套都要 PASS**，失败信息带配置名。想直接看字节用 `firmware/tools/dump_cfg_desc.py`。
- **未上机**：主机是否真的看到断开→重连、来回切是否都恢复、切回后 pyOCD 能否 attach，全部未实测；
  这也是它还不进出货清单的原因。

### 灯效选型

桌面余光可见 `PATTERN=0 BRIGHTNESS=1`（默认已调定）；颜色流动 `P=2 B=2`；"有东西在动" `P=3 B=0`；
几乎不亮 `P=5 B=0`；仪表数字感 `P=1 B=2`。**完整 24 种组合见技能 `moepcb-led-patterns`。**
别用 `PATTERN=0 BRIGHTNESS=0` 表达"暗"——底色 1/255 与全黑难辨，会和 `PATTERN=5 BRIGHTNESS=0` 撞观感。

**活动指示会覆盖图案**：DAP 有流量时显示探针状态，停止约 0.6 s 后自动回到选中图案。

---

## 技能

- [**ch32v-bootloader-ota**](.agents/skills/ch32v-bootloader-ota/SKILL.md) —— 改 `Link_bootloader.ld` / `Link_ble_app.ld` / `bootloader_main.c` / `moepcb_boot_core.c` / `moepcb_ota.c` / `ota_flash.py` / `web/src/ota.ts`，或排查 Bootloader 跳转死机、搬运复位、OTA 慢。含 480 KiB 分区表、`mstatus=0x1888`、`IWDG` 喂狗与 256 B 快速页编程约定
- [**moepcb-led-patterns**](.agents/skills/moepcb-led-patterns/SKILL.md) —— 改灯效、调相位/亮度/情绪层、排查动画不对。**先读它再动 `led_animation.c`**
- [**ch32v-irq-trap-exit**](.agents/skills/ch32v-irq-trap-exit/SKILL.md) —— **动任何 `*_IRQHandler` / 排查「开无线电就死、USB 枚举了却不应答、mcause=2 且 mepc 是常量」之前先读它。** 本工具链忽略 WCH 的中断属性，入口不自己 `mret` 就会毁掉栈

---

## 虚拟串口（cirno）

`usb-dap-native-runtime-vcp` 在复合设备上挂 USB CDC-ACM，桥到 **USART1**：
**H1.2 = PA9 = TX**、**H1.4 = PA10 = RX**，据 `Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt`
（`'$1N175' ; R6.1 U6.2` / `PA9 ; R6.2 U2.44`；`'$1N176' ; R7.1 U6.4` / `PA10 ; R7.2 U2.45`；R6/R7 均 100Ω）。
H1.2/H1.4 归属经 `h1-pinmap` 实测确认（PA9=125Hz、PA10=250Hz，短接时呈双频三台阶）。

- ⚠️ **实现分两版**：本分支 `cirno` 的 `uart_bridge.c` 是 TXE/RXNE **中断版**（从未经硬件验证 TX 成功）；
  已验证的是**未合并分支 `vcp-dma-refactor`** 上的 **DMA 版**（USART1 RX = DMA1 Channel5，TX = 主循环有界 polling，
  无 `USART1_IRQHandler`）。要复现验收结果，先切分支或合 branch。
- ✅ 2026-10-09 STCISP 烧录验收（分支镜像，AI8051U，Windows）：冷启动握手→下载一把过。
  修了三个叠加 bug：纯波特率切换改在线重写 BRR（在途字节不断）、SERIAL_STATE 的 RTS
  从 OverRun 位搬到 DSR、SET_LINE_CODING 的 OUT 数据阶段后补 arm EP0 状态包
 （真切波特率 5.3s→3ms）。详见分支 `BENCH_LOG.md`（2026-10-09 两节）。
- ✅ 2026-10-08 硬件验收（分支镜像，`BENCH_LOG.md`）：CDC 枚举出 `/dev/ttyACM0`；
  透明桥 `vcp_loopback.py` **10/10 轮**（64B/轮，115200 8N1）；115200→9600→115200 切换不断；
  PA9 波形 115200 解码正常、空闲 3.31V；DAP 无退化。**自检镜像的 `DMR` 记录是 COBS 二进制帧，
  只能用 `vcp_dma_read.py` 解，不能用普通串口终端看。**
- VCP 回环测试（TX-RX 短接 H1.2–H1.4，保持 CH3 在 H1.2 上可同时看波形）：

```bash
python3 firmware/tools/vcp_loopback.py --device /dev/ttyACM0 --rounds 10
python3 firmware/tools/vcp_loopback.py --device /dev/ttyACM0 --rounds 3 --baud 9600
```

- PA9/PA10 是 USART1 的**默认**复用引脚，**不用开 AFIO 重映射**。
  ⚠️ **不要调 SDK 的 `GPIO_PinRemapConfig()`**：它的 PCFR1 分支有
  `tmpreg |= ~DBGAFR_SWJCFG_MASK`，会把 SWJ 掩码外的每位都置 1 再写回 AFIO ——
  而本探针的 SWD 通路正依赖那些位。`uart_bridge.c` 因此只开 GPIOA/USART1 时钟，不碰 AFIO。
- **PB10/PB11（USART3）同样合适但板上够不着**：cirno 网表里这两个脚是单脚悬空网络。
  别把它当成 cirno 的可用 UART。
- PA9 是 AF 推挽、PA10 是浮空输入，**都是 3.3V CMOS**。目标板若发 5V UART 需外部电平转换；
  网表里的 100Ω 只限流不降压。
- EP5 OUT / EP6 IN / EP7 IN 是这块 USBFS **最后三个端点**，用完无余量；
  配置描述符因此从 64 → 130 字节、2 → 3 个接口 + 1 个 IAD。
- 改 USB 描述符后必跑 `python3 firmware/tools/check_cfg_desc.py <elf>`；
  改完校验器本身跑 `mutate_cfg_desc.py`，确认它还能抓错。
- ⚠️ `USART_DeInit()` 是**整外设复位**（RCC 复位脉冲），以下两版都要小心。
  中断版靠 `RXNEIE` 接收：改线序后必须重使能，否则改一次波特率就永久收不到。
  DMA 版纯波特率切换已不再经过它（在线重写 BRR，2026-10-09），只有帧格式变化
  才走停 DMA→DeInit→重配→重启；门控仍要求先排空 DMA 积压、发完 TX 并见 TC。
- 设计细节见 [`firmware/tools/VCP_SERIAL.md`](firmware/tools/VCP_SERIAL.md)。
  ⚠️ 该文档写于 TXE 中断版时期，文末「USART1 没有移位输出」一节已被 10-08 实测推翻
  （同引脚配置下 DMA 版发射正常）；读它只取引脚/端点/描述符事实，结论以 `BENCH_LOG.md` 为准。

---

## 不可违反的实验纪律

历史排障教训（已清理旧归档；以下每条都曾浪费过时间）：

1. **仪器没验证就下结论。** 引入任何新仪器/接口/探针/脚本，先证明它能给出正确结果，再用它下结论。
2. **自研工具的「失败」读数不构成硬件结论。** 要论证硬件有问题，必须至少有一条**非自研路径**（pyocd / OpenOCD）在同一台面给出同一失败。
3. **对照实验必须先证明它在「已知能工作」的那一侧能工作。**
4. **一次用例只能读一次，读在最后。** 一次失败读会污染后续状态。
5. **每轮开头核对基线，不 OK 就标作废、不产出数据。**
6. **任何「设备认不出来 / claim 失败 / 超时」类错误，先 `ps` 查残留进程再解读。** 启动长时工具必须用 `timeout -k`。
7. **物理状态会在会话中途静默改变。** 每轮开测前先确认基线还成立。
8. **一个数在两种状态下相同时，它不携带信息。**
9. **一条讲得通的机制不等于机制。** 写进提交的假设必须标明"已测/未测"。
10. **判决基准会静默失效，失效时读数和「故障消失」一模一样。** 基准没恢复前不做对比实验。
11. **通道归属用跳变/周期性判定，不采信人工标签。** 「通道被命名了」不等于「通道被验证过」。
12. **示波器纪律**：10x 探头；先设时基 → 再设水平延迟（= 时基×4）→ 再 SINGLE 武装；**先截图后导 CSV**；`STOP` 后不发 `AUTO`/`RUN`/`WFSU`（会清帧）。CSV 只覆盖记录的一部分，**点数为 0 或落在空档都不等于没有波形**。

---

## WS2812 调试约束

- 光效设计范式（相位扇、样式族、全局 morph、时序常量）见技能 `moepcb-led-patterns`。
- **C 的 `%` 保留被除数符号，和 Python 不同**：`(uint8_t)((cnt - phase) % 40)` 在 `cnt < phase` 时得到 `246~255`。用 Python 复核会得出相反结论。`led_animation.c` 用 `WrapDelta()` 归一。
- **随机数发生器的步数不能随事件变化**：`NextRandom()` 输出线性相关，事件多抽 2 步会让抽样相位漂移（实测 icy 命中率 0.500% → 0.380%）。`MixRandom()` 负责打断相关性。
- WS2812 输出用裸机 RISC-V 汇编时序；**当前启动环境中不要在发送函数内读写 `mstatus` CSR**，否则程序在第一个数据位前停住。实测波形约 `800 kHz`、高电平约 `340 ns`，可作逻辑分析仪的基本判据。
- 排查时先烧持续重复的固定帧再判断有无波形；只在启动阶段发一帧容易因错过触发而误判。
- QingKe V4 的 SysTick 轮询必须置 `STK_CTLR` 的 `STRE`（bit3 自动重载）；`STRE=0` 时非阻塞计时会永久停在第一帧，只有 `INIT`（bit5）能重新装载。
  参考：[openwch/ch32v20x](https://github.com/openwch/ch32v20x)；寄存器见 QingKe V4 手册 System Timer 章节。