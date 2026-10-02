# ReimuMoePCB DAPLink

CH32V208WBU6 PCB 调试器固件，目标是通过 USB HID 提供 ARM CMSIS-DAP/SWD 探针；`firmware/` 是可执行代码入口，PCB 网表和图案转换脚本位于仓库根目录。`reimu` 与 `cirno` 分支对应不同的 WS2812 硬件变体。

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

### 同一条错误，这个项目犯了十六次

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

除 SWD 读目标之外全部正常：LED / WS2812 灯效、触摸、CMSIS-DAP 命令层、USB HID、
pyocd 兼容性都可用。**SWD 读目标这一条是未解决故障**，不影响其余功能。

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

- SWD 目标访问的有效 ACK 是 `0b001`；`0b111` 是目标没认出帧，`0b100` (FAULT) 是
  **认出了帧但这次访问失败**。**这两者含义完全不同，排查方向也不同**，
  不要把 `0b100` 也当成"没接上目标"。`0b111` 不能当作 IDCODE 成功。
- **空排针上读到 `0b111` 不能证明 SWDIO 通路是通的**：`PIN_SWDIO_OUT_DISABLE()` 打开的是 MCU 自己的弱上拉，所以"线断在引脚之后"读到的完全一样。
- **区分不了的两件事要说清**：`0b111` 无法区分"没接目标"和"线断在 MCU 引脚之后"（两者都是同一个内部弱上拉在起作用）；`--swdio-level` 的 `0xFF` 只能排除"短到地"，因为一个接上但空闲的 STM32 其 PA13 就是高阻脚，和没接在电气上等价。真正能判"接通了没有"的是上面的抖动密度法。
- `DAP_SWD_Sequence` 请求格式必须包含命令号、序列数量、每个 sequence info 和数据；常见错误是漏掉序列数量字节。
- SWD 波形采集固定使用 CH0=SWCLK、CH1=SWDIO、CH2=RST；目标复位未接出时 CH2 没有有效目标复位波形。
- 判"引脚到焊盘通不通"时**只信"驱高"**：CH0/CH1 接 H1.7/H1.9，固件 `--drive 1,1` 后读到 1 才是通。读到 0 分不清"驱低"和"线没接"，因为仪器自己的上拉/下拉造不出 1 但能造出 0。**注意 CH1 浮空时读数就是 0，和"被驱低"一样**，所以空闲电平完全不携带信息——空排针和接着没电的目标，测到的空闲电平逐位相同。
- **目标不响应时的排查顺序**：先确认目标带电（用 H1.1 的 5V 或 H1.3 的 3V3 供电时，目标的电源灯必须亮），再确认共地，再确认四根线没接反，最后才怀疑固件。协议层无应答的表现是 ACK 恒 `0b111`、读回全 0，与速率（10 kHz~2 MHz 试过）、周转/数据相位配置、读哪个 DP 寄存器都无关。
- **判"目标有没有真的接到 SWD 线上"看 CH1 抖动密度，不要看电平**。用 `--idcode-loop 1.6` 抓 4 MHz × 1 s，实测噪声底噪 `112.6 ± 3.2` 次/毫秒（8 次采样，范围 105~116），释放期高电平 `0.9979 ± 0.00006`。目标接上并共地时同一配置实测 **180 次/毫秒**，高出 21σ。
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
