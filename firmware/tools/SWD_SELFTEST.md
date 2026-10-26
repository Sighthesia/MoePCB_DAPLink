# SWD 上电自检：接线问题还是逻辑分析仪问题

一句话目的：逻辑分析仪在 SWD 焊盘上什么都看不到时，用**不需要主机、不需要 USB** 的固件把变量从三个缩到一个。

## 为什么需要它

平时看不到波形，可能来自三个地方：

1. 逻辑分析仪程序（采样率、通道、触发、没共地）
2. 接线（R10/R12、焊盘、探针夹点）
3. 固件配的引脚根本不对

`usb-dap-native-runtime` 三个都沾：它要等 USB 枚举完成才 `DAP_Setup()`，没有 hidraw 命令就一条 SWD 都不发。所以上电自检固件把主机这一层整个拿掉，从复位开始自己发。

## 板子上会出现的三个信号

| 信号 | 走哪根线 | 内容 |
|---|---|---|
| 控制 | 灯带数据线（PA2 / PA13） | 约 1.6 kHz 方波，和 SWD 一点关系都没有 |
| 签名 | SWDIO（H1.9） | 32 个时钟的 `A5 5A A5 A5` |
| 应答 | SWDIO（H1.9） | 紧跟签名之后的 DP IDCODE 读，三个周转时钟 |

控制信号是关键：它和 SWD 不共用任何一段通路。**控制看得见、SWD 看不见，就不可能是逻辑分析仪的锅。**

控制方波取 1.6 kHz 是有意的：万一采样率退到 20 kHz 默认值，每个半周期仍有 12 个样本，
控制线照样测得出来——而"仪器坏了"这个结论正是这个测试要排除的东西，不能它自己先失效。

上电后**板载 LED（PA3）应该以约 1.6 kHz 闪**。这是"自检固件确实在跑"最直接的证据；
灯带此时的颜色没有意义（控制方波把它打成了一串无意义的码流）。

> **PA3 的两种身份不要混淆。** 在 `swd-selftest` 镜像里 PA3 是心跳 LED
> （`firmware/dap/swd_selftest_main.c` 的 `HEARTBEAT_PIN`）；
> 在**运行镜像** `usb-dap-native-runtime` 里 PA3 是 nRESET 通路
> （`firmware/cmsis_dap/DAP_config.h`，PA3 → R14 → H1.11）。
> 所以自检镜像**不具备** connect-under-reset 能力，两者不可互相类比。

## 烧哪一版

两个镜像，同一段代码，只是 SWD 引脚对不同。**本板实测通的是 PB13/PB15**，所以它是默认：

```bash
# A 版：PB13 / PB15 —— 本板默认，2026-09-28 实测两路都通
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest

# B 版：PA5 / PA7 —— reimu 分支的引脚对，保留用来做 A/B 对比
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest-reimu
```

`SWDCLOCK=1000000` 可以改时钟，默认 100 kHz 是为了让慢速采样率的仪器也能看清。

烧录走 USB ISP，让芯片进 `4348:55e0` bootloader，然后：

> ⚠️ 这是诊断镜像，`firmware/build.sh` 会把它从 `build/` 里清掉。先跑上面的 make 命令现编，`wchisp flash` 才有东西可烧。

```bash
wchisp flash firmware/build/cirno_swd_selftest.bin       # A 版 PB13/PB15
wchisp flash firmware/build/cirno_swd_selftest_reimu.bin # B 版 PA5/PA7
```

烧完灯带应该常亮一个颜色（控制方波的副产物），SWD 两根线上应该一直有波形。

## 接线

| 逻辑分析仪 | 接到 |
|---|---|
| GND | H1.5（必须共地，否则什么都不对） |
| CH0 | H1.7 = CLK_O |
| CH1 | H1.9 = DIO_O |
| CH2 | 灯带数据线（LED 排针的 DI） |

CH2 不能省，也**不要接 RST**。目标复位在这块板上根本没接出去（见 AGENTS.md「硬件映射」），
CH2 接 RST 只能看到一条恒高线，等于把唯一能证明"仪器这一侧没问题"的信号浪费掉。
另外，SWDIO 空闲时被上拉拉高本来就长得和"探针没驱动"一模一样，
没有控制线就没法把"板子没发"和"探针夹在别人家线上"分开。

## 跑

```bash
python3 firmware/tools/swd_selftest_check.py --list          # 先看仪器和通道名
python3 firmware/tools/swd_selftest_check.py --channels D0,D1,D2 --image cirno
```

通道名不是 `D0,D1,D2` 就按 `--list` 里的填。`--image` 只是让工具在结论里多给一句下一步。

**自检固件没有 USB，这是设计如此**，所以烧进去之后 `lsusb` 里不会有 `1a86:8019`，
这是正常的，别拿它当故障。

## 灯带数据线接不上时的做法

接不到灯带 DI（不想为了一根控制线去动排针）也能测。改成对比**空闲**和**主机发命令**两段：

```bash
# A 段：探针什么都不发
sigrok-cli -d <设备> -D -C D0,D1,D2 -c samplerate=4M -O binary --samples 1500000 > idle.bin

# B 段：开着采集的同时让主机发 SWCLK
python3 firmware/tools/dap_probe.py --burst 0.2 --clock 100000
```

`--burst` 不需要目标芯片，时钟是探针自己发的，所以逻辑分析仪可以先摆好再敲命令，
不用配合复位抓上电沿。

判读只看 CH0：

| A 段 CH0 | B 段 CH0 | 结论 |
|---|---|---|
| 全平 | 干净方波，周期 = 1/时钟 | SWCLK 那一路（PB13 → R10 → H1.7）是通的 |
| 全平 | 全平 | 那段断的，或探针没夹在 H1.7 |
| 有噪声 | 和 A 段一样 | 两段没区别 = 探针的波形根本没到焊盘 |

A 段本来就会有噪声——浮空的驱动输出就是这样。**关键不是"有没有波形"，而是"发命令之后
有没有变化"。** 这一步能把"PB13 引脚对不对"和"R10/H1.7 那段通不通"分开。

### 目标不接的时候，别指望 IDCODE

`dap_probe.py --idcode` 读到 `0b111` 时，说明 SWDIO 被上拉了而线上没有调试口。
但**上拉可能来自 MCU 内部的弱上拉**（`PIN_SWDIO_OUT_DISABLE()` 打开的就是它），
所以 H1 排针是空的时候，读到 `0b111` 和"线断在 MCU 引脚之后"是**完全一样**的。
没有目标就没法用软件区分这两者，只能靠逻辑分析仪从焊盘那一侧看。

### 已知的坑：fx2lafw

用 FX2 LA（`fx2lafw:conn=x.xx`）时注意三件事，都是实测踩出来的：

1. **别传 `-g`**。只要命令里带 `-g logic`，`samplerate` 就报
   `not applicable`，采集会悄悄退回 20 kHz 默认值——而 20 kHz 根本分辨不出
   100 kHz 的 SWD 时钟，然后工具会**非常有信心地**报"焊盘上什么都没有"。
   脚本因此把 `--channel-group` 默认留空。
2. **别用 `--get samplerate` 核对采样率**。那是另一个进程、另一条设备句柄，
   无论采集用了多少都报默认 20 kHz。只有 `-O hex` 的头部
   （`Acquisition with 3/8 channels at 4 MHz`）说的是采集真正跑的速度。
3. **同一条命令会间歇性失败**。设备 USB 抖一下，`samplerate` 就报一次
   `not applicable`。脚本会先重试再放弃，不会因为一次抖动就永久降级采集。

确认自己真的跑在 4 MHz：

```bash
sigrok-cli -d fx2lafw:conn=<x.xx> -D -C D0 -c samplerate=4M -O hex --samples 8
```

4. **采样率不够时工具会拒绝下时序结论**。低于每个 SWD 时钟 8 个样本时，它只给控制线的
   结论（仪器这一侧排除了），然后停下要求你提高采样率。整齐的方波在 20 kHz 下有时还能
   碰巧解出来，真实非对称波形不会——所以宁可不给结论，也不给一个自信的错结论。

## 结论怎么读

| 控制线 | SWCLK | 签名 | 结论 |
|---|---|---|---|
| 无 | — | — | 仪器这一侧：采样率太低 / 探针没接 / 没共地 / 没烧自检固件 |
| 有 | 无 | — | 固件配的引脚对没接到 H1.7，或者 R10 那一段断了 |
| 有 | 有 | 无 | 时钟通、DIO 不通：SWDIO 没配成输出 / R12 或 H1.9 断了 / DIO 短到地 |
| 有 | 有 | 有 | MCU 到焊盘这段是通的，看 ACK |

ACK 四种结果，**含义不同，不要混为一谈**：

| ACK | 名称 | 含义 |
|---|---|---|
| `0b001` | OK | 目标正常应答，探针到目标整条链路都通 |
| `0b101` | WAIT | 目标认出了帧，这次访问没完成（可重试） |
| `0b100` | FAULT | **目标认出了帧，但这次访问失败** —— 说明目标确实接管了总线 |
| `0b111` | 无应答 | 线上只有上拉，目标没认出帧：目标没上电 / SWDIO 到目标那半段没接 |

⚠️ **`0b111` 与 `0b100` 绝不能等同。** `0b111` 是「那头没东西」的默认答案，无法区分
「目标不应答」「线没接到目标」「探针根本没在驱动」；而 `0b100` 证明目标**确实在应答**。
排查方向完全不同：看到 `0b100` 应该去查访问本身（寄存器偏移、时序、上一次访问的状态），
而不是去查接线。当前状态见 `docs/CURRENT_STATE.md`。

## 两版都测

**本板（2026-09-28）已经测完：A 版（PB13/PB15）通，B 版（PA5/PA7）在这块板上接不到任何东西。**
所以 `DAP_config.h` 的默认已经是 PB13/PB15。下面这套判读留着给以后换板或改版时用：

A 版没波形、B 版有 → 固件的 SWD 引脚配错了，改 `DAP_config.h` 的默认。
两版都没波形 → SWD 那一路（R10 / H1.7）真的断了，查焊接。
两版都有 → 引脚对不是问题，去看 ACK。

## 顺便排除"脚本自己的问题"

不接任何硬件，用合成波形跑一遍分析链路：

```bash
python3 firmware/tools/swd_selftest_check.py --simulate target      # 期望 ACK 0b001
python3 firmware/tools/swd_selftest_check.py --simulate no-swd      # 期望报"控制好、SWCLK 没波形"
python3 firmware/tools/swd_selftest_check.py --simulate flat        # 期望报"仪器这一侧没通"
```

如果这三条结论不对，那就是脚本的问题，跟板子无关。
