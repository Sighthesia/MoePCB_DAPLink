# ReimuMoePCB DAPLink

CH32V208WBU6 PCB 调试器固件，目标是通过 USB HID 提供 ARM CMSIS-DAP/SWD 探针；`firmware/` 是可执行代码入口，PCB 网表和图案转换脚本位于仓库根目录。`reimu` 与 `cirno` 分支对应不同的 WS2812 硬件变体。

## 结构

- `firmware/dap/`：WCH USBFS/HID 驱动和 DAP 传输适配层；`usb-dap-native-runtime` 是主验证路径。
- `usb-dap-native-runtime` 是同时提供 CMSIS-DAP/SWD 和 WS2812 动画的统一烧录镜像；共享动画由 `firmware/dap/led_animation.c/.h` 持有。
- `firmware/main.c` 仅保留 LED-only 诊断入口，不是统一运行态入口。
- `firmware/cmsis_dap/`：CMSIS-DAP 核心及本板 `DAP_config.h`；SWD 引脚对由 `SWD_PINS_CIRNO` 宏二选一，默认 PA5/PA7，`-DSWD_PINS_CIRNO` 时切到 PB13/PB15（见下文"引脚争议"）。
- `firmware/tools/`：Linux hidraw 探测和 SWD 波形触发脚本。
- `firmware/tools/SWD_SELFTEST.md`：上电自检流程，用来区分"硬件接线问题"和"逻辑分析仪程序问题"。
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
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest         # PA5/PA7
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest-netlist # PB13/PB15
```

两版只有 SWD 引脚对不同，帧内容完全一致，因此可以在同一组焊盘上直接对比。
检测步骤见 `firmware/tools/SWD_SELFTEST.md`，判读脚本是
`firmware/tools/swd_selftest_check.py`。

选一个灯效烧进去看（`PATTERN` 只决定**上电模式**，默认 0）：

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> PATTERN=2 all usb-dap-native-runtime
```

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
（摸裙切模式的钩子，`PC3` 接线后由上升沿调用）。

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
（摸头切亮度的钩子，`PC5` 接线后由上升沿调用）。活动指示不跟档位走，刻意保持高亮。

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

## 硬件映射与烧录

- USB：PB6=D-、PB7=D+，不是 PA11/PA12。
- SWD 输出：见下文「SWD 引脚争议」。目标是 `CLK_O` 经 R10、`DIO_O` 经 R12 到达 H1 焊盘。目标复位未连接，`U2.8/NRST` 只复位探针主控。
- H1 测量点：H1.7=CLK_O、H1.9=DIO_O、H1.5=GND。
- 待记录的 MoePCB 风格触摸输入：裙子=PC3、饰品=PC2、胸部=PC4、头部=PC5；当前待机光效固件暂不初始化、读取或响应这些引脚。
- 目标 ARM 芯片不使用 WCH RISC-V 调试协议。
- 通过 USB ISP 烧录时让芯片进入 `4348:55e0` bootloader；`wchisp` 每次 USB 会话只执行一个操作，已进入 bootloader 后直接烧录对应分支镜像：`reimu` 使用 `firmware/build/reimu_usb_dap_native_runtime.bin`，`cirno` 使用 `firmware/build/cirno_usb_dap_native_runtime.bin`，不要先执行 `probe`。

## SWD 引脚争议

两套网表对同一块板给出不同的 SWD 引脚，而 `DAP_config.h` 一直用的是 `reimu` 那一套：

| 来源 | SWCLK | SWDIO |
|---|---|---|
| `Netlist_ReimuMoePCB_..._2026-09-23.txt` | `CLK_O` = R10.1 + U2.21 = PA5 | `DIO_O` = R12.1 + U2.23 = PA7 |
| `Netlist_CirnoMoePCB_..._2026-09-27.txt` | `CLK_O` = R10.1 + **U2.36 = PB13** | `DIO_O` = R12.1 + **U2.38 = PB15** |
| `DAP_config.h` 默认（历史） | PA5 | PA7 |

封装引脚号依据 CH32V208 数据手册：PB12=35、PB13=36、PB14=37、PB15=38、PA13/SWDIO=48；
`reimu` 网表里 `PB15 ; U2.38` 与此吻合。`cirno` 网表里 PA5=U2.21、PA7=U2.23 是**单脚网络**，
没有接任何东西——若网表为准，默认那一对引脚根本到不了 H1.7/H1.9。

注意 `cirno` 网表在灯带上也有同类偏差（`DI` 标 PA13/U2.48，实测 PA2），所以这份网表不能
直接当定论。**用 `swd-selftest` / `swd-selftest-netlist` 两版实测决定**，别靠推理改默认值。

`DAP_config.h` 里 SWDIO 的方向切换必须按引脚号选 `CFGLR`/`CFGHR`：0-7 在 `CFGLR`，
8-15 在 `CFGHR`。PB15 走错寄存器的话引脚会一直停在输入模式。

## 诊断边界

- SWD 目标访问的有效 ACK 是 `0b001`；`0b111` 是无效/无目标响应，不能当作 IDCODE 成功。
- `DAP_SWD_Sequence` 请求格式必须包含命令号、序列数量、每个 sequence info 和数据；常见错误是漏掉序列数量字节。
- SWD 波形采集固定使用 CH0=SWCLK、CH1=SWDIO、CH2=RST；目标复位未接出时 CH2 没有有效目标复位波形。

## 技能

| 技能 | 何时加载 |
|---|---|
| [moepcb-led-patterns](.agents/skills/moepcb-led-patterns/SKILL.md) | 改灯效、加光效、调相位/亮度/情绪层、排查动画不对；先读它再动 `led_animation.c` |

## WS2812 调试约束

- 光效设计范式（相位扇、样式族、全局 morph、时序常量）见技能 `moepcb-led-patterns`。
- **C 的 `%` 保留被除数符号，和 Python 不同**：`(uint8_t)((cnt - phase) % 40)` 在 `cnt < phase` 时得到 `246~255` 而非正确值。用 Python 复核这段算术会得出相反结论。`led_animation.c` 用 `WrapDelta()` 归一。
- **随机数发生器的步数不能随事件变化**：`NextRandom()` 的 LFSR 输出线性相关，事件多抽 2 步就会让抽样相位漂移（实测 icy 命中率从 0.500% 掉到 0.380%）。`MixRandom()` 负责打断相关性。
- WS2812 数据输出使用 `firmware/dap/ws2812.c` 的裸机 RISC-V 汇编时序；当前 CH32V208 启动环境中，不要在发送函数内读写 `mstatus` CSR。实测这会使程序在第一个数据位输出前停住。
- 发送修复后的实测波形约为 `800 kHz`、高电平约 `340 ns`，可作为逻辑分析仪的基本判据。
- WCH QingKe V4 的 SysTick 轮询计时必须置 `STK_CTLR` 的 `STRE`（bit3，自动重装载）。`STRE=0` 时计数器越过 `CMP` 后继续递增，`CNTIF` 只置位一次，非阻塞计时会永久停在第一帧；重写 `CMP` 无法重启已在运行的计数器，只有 `INIT`（bit5）能重新装载 `CNT`。SDK 参考：https://github.com/openwch/ch32v20x ；寄存器参考：QingKe V4 Microprocessor Manual System Timer 章节。
- 排查时先烧录持续重复的固定红色帧，再判断数据线是否有波形；只在启动阶段发送一帧容易因错过触发而误判为无输出。
- `reimu` 使用 PB13/PA2 双路输出；`cirno` 使用 PA2 单路输出。若无波形，先用对应引脚输出低频方波验证 GPIO、时钟和外部连接，再继续调整 WS2812 时序。
