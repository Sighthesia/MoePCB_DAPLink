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
| 控制 | 灯带数据线（PA2 / PA13） | 约 0.5 kHz 方波，和 SWD 一点关系都没有 |
| 签名 | SWDIO（H1.9） | 32 个时钟的 `A5 5A A5 A5` |
| 应答 | SWDIO（H1.9） | 紧跟签名之后的 DP IDCODE 读，三个周转时钟 |

控制信号是关键：它和 SWD 不共用任何一段通路。**控制看得见、SWD 看不见，就不可能是逻辑分析仪的锅。**

## 烧哪一版

两个镜像，同一段代码，只是 SWD 引脚对不同：

```bash
# A 版：PA5 / PA7 —— 之前所有固件一直用的那一对
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest

# B 版：PB13 / PB15 —— cirno 网表上真正接到 R10/R12 的那一对
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<prefix> swd-selftest-netlist
```

`SWDCLOCK=1000000` 可以改时钟，默认 100 kHz 是为了让慢速采样率的仪器也能看清。

烧录走 USB ISP，让芯片进 `4348:55e0` bootloader，然后：

```bash
wchisp flash firmware/build/cirno_swd_selftest.bin        # A 版
wchisp flash firmware/build/cirno_swd_selftest_netlist.bin # B 版
```

烧完灯带应该常亮一个颜色（控制方波的副产物），SWD 两根线上应该一直有波形。

## 接线

| 逻辑分析仪 | 接到 |
|---|---|
| GND | H1.5（必须共地，否则什么都不对） |
| CH0 | H1.7 = CLK_O |
| CH1 | H1.9 = DIO_O |
| CH2 | 灯带数据线（LED 排针的 DI） |

CH2 不能省。它是唯一能证明"仪器这一侧没问题"的信号。

## 跑

```bash
python3 firmware/tools/swd_selftest_check.py --list          # 先看仪器和通道名
python3 firmware/tools/swd_selftest_check.py --channels D0,D1,D2 --image pa
```

通道名不是 `D0,D1,D2` 就按 `--list` 里的填。

## 结论怎么读

| 控制线 | SWCLK | 签名 | 结论 |
|---|---|---|---|
| 无 | — | — | 仪器这一侧：采样率太低 / 探针没接 / 没共地 / 没烧自检固件 |
| 有 | 无 | — | 固件配的引脚对没接到 H1.7，或者 R10 那一段断了 |
| 有 | 有 | 无 | 时钟通、DIO 不通：SWDIO 没配成输出 / R12 或 H1.9 断了 / DIO 短到地 |
| 有 | 有 | 有 | MCU 到焊盘这段是通的，看 ACK |

ACK 三种结果：

- `0b001` 目标应答，探针到目标整条链路都通
- `0b111` 线上有上拉但没人应答，问题在目标一侧：目标没上电 / SWDIO 到目标那半段没接
- 其它值：不是有效应答，有效的只有 `0b001`

## 两版都测

A 版没波形、B 版有 → 固件的 SWD 引脚配错了，`DAP_config.h` 里要把默认改成 `PB13/PB15`。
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
