# 触摸遥测（`cirno_touch_telemetry.bin` + `touch_telemetry.py`）

把触摸读数从"数灯条上的格数"换成"脚本直接读数值"。之前所有触摸结论都是靠 6 颗 WS2812、每颗 2 bit 人工解码得到的，没有 delta、没有噪声、没有邻路串扰——这一套就是为了把这三样补齐。

## 1. 构建与烧录

```bash
make -C firmware SDK_DIR=../vendor/ch32v20x CROSS_COMPILE=<工具链前缀> touch-telemetry
wchisp flash firmware/build/cirno_touch_telemetry.bin
```

> ⚠️ 这是诊断镜像，`firmware/build.sh` 会把它从 `build/` 里清掉。先跑上面的 make 命令现编，`wchisp flash` 才有东西可烧。

带参数构建（与要验收的运行镜像用同一组参数，读数才对得上）：

```bash
# 头部慢窗口 + 头部阈值 120（当时那次实验用的参数；现在源码默认已是 239.5 周期 / 800 循环 / 阈值 80）
make -C firmware ... touch-telemetry \
  TOUCH_ADC_SAMPLE_TIME_HEAD=ADC_SampleTime_239Cycles5 \
  TOUCH_CHARGE_DELAY_LOOPS_HEAD=800 TOUCH_THRESHOLD_HEAD=120
```

⚠️ 改了任何 `TOUCH_*` 变量都要先 `rm firmware/build/cirno_touch_telemetry.elf`，make 不会因为变量变化重编。

这个镜像的 USB 设备与运行镜像**同一套描述符**（CMSIS-DAP v1 HID + CMSIS-DAP v2 vendor + CDC-ACM），因为那套枚举是已经上机验证过的，而且 `tools/check_cfg_desc.py` 会闸住它。区别只在应用层：不调 `DAP_Setup()`、不服务 DAP、无 BLE、无 UART 桥。

主机侧出现 `/dev/ttyACM*` 就说明镜像对了；`pyocd list` 也会把它列成探针，别在意。

## 2. 跑脚本

```bash
python3 firmware/tools/touch_telemetry.py                  # 自动按 1a86:8019 选口
python3 firmware/tools/touch_telemetry.py --csv /tmp/head.csv
python3 firmware/tools/touch_telemetry.py --pad head --still 8 --press 8
```

脚本分两段：先 5 秒"全部不要碰"（测噪声底），再提示你把手指按在指定焊盘上保持 6 秒（测按下电平与邻路串扰）。全程别松手、别换位置。

按了 PB8 按键（焊盘锁定）也能测：锁定只静音焊盘动作，不改变读数。报告最后一行
`lock 锁定样本 n/N` 会告诉你这次采集里有多少样本是锁定状态下录的。

> 遥测镜像对按键只做短按锁定，**长按也是一次锁定**：手势分级（1.5 s / 3 s）只装在两个出货镜像里，
> 不装在这里，免得采集中途被背光闪烁或模式切换打断。

**不要选错口**：脚本按 VID:PID 走 sysfs 找设备，Horco 基准机上那个 CDC 口不会被选中。

压力扫描模式（推荐用于这一轮头部排障）：

```bash
python3 firmware/tools/touch_telemetry.py --pad head --ramp
```

第二段改成"先轻按，再在 15 秒内慢慢加力到最重"，每秒一行打印三路的 delta。
**本板的响应不是单调的**：轻按使读数升高（电荷分享），重按使读数降低（手指在固定充电窗内给焊盘加载），
中间有零点。零点那一档就是"怎么按都没反应"的区间，所以要把整条曲线看清楚，而不是只测一个力度。

## 3. 输出怎么读

```
  pad         n     mean    sigma      p50      p95      max
  head      483    149.5      2.0      149      153      156
```

- `p50`：按压时的典型 delta，**这是阈值该放的地方之下的量级**
- `sigma`（静止段）：噪声；阈值必须明显高于它
- `p95/max`（静止段）：噪声上界，阈值必须高于它
- 另一路的 `p50` 在"按 head"时的比值 > 50% → 仲裁（领先 1.5 倍）可能压住真按的那一路

脚本最后给一行建议阈值，判据是：

```
噪声上界 × 1.5  <  阈值  <  按下 10% 分位 × 0.8
```

`余量 = 按下 10% 分位 / 阈值`，小于 1.3 倍说明按压仍然偏难——这时该加信号（窗口/充电/硬件），而不是继续压阈值。

## 4. 报文格式（需要自己解析时）

```
# cirno-touch-telemetry 2 cfg=thr=200/200/80 st=1/1/7 chg=200/200/800 smp=20 iso=0 pol=0/0/1
D,<ms>,<raw0>,<raw1>,<raw2>,<base0>,<base1>,<base2>,<d0>,<d1>,<d2>,<act>,<lock>
```

- 焊盘顺序 = skirt, chest, head（蓝 / 红 / 绿）
- `d = raw - base`，可为负
- `act` 是 `Touch_Input_Active()` 的位掩码（bit0 裙 / bit1 胸 / bit2 头），用的就是本次构建写入的阈值
- `lock` 是 `Touch_Input_Locked()`（0/1）。按一下 PB8 按键切到 1，再按切回 0。
  锁定只静音三路焊盘的**动作**（亮度 / angry / 换图案），采样、基线跟踪和 `act` 照常，
  所以锁定期间录到的 `d` 依然是有效读数，只是灯条不会响应。
  **遥测镜像不接 `LED_Animation_SetLocked()`**，背光在锁定期间也不亮——这一列是这里唯一能看锁定状态的地方。
  这个镜像**故意不接按键手势分级**（`panel_key.c`）：它只认 `Key_Input_Pressed()` 的短按，
  长按在这里同样是切一次锁定，不会去动蓝牙/MIDI，也不会闪背光——目的就是不干扰地读数值。
- `pol` 是该路的判定极性：`0` = 只认正向，`1` = `|delta|`（正负都算）
- `cfg` 里的 `st` 是 ADC 采样时间码（0=1.5 / 1=7.5 / 2=13.5 / 3=28.5 / 4=41.5 / 5=55.5 / 6=71.5 / 7=239.5 周期），`chg` 是充电循环数，`smp` 是每读数平均样本数，`iso` 是邻路隔离开关
- 报头第一版（`cirno-touch-telemetry 1`）的 `D` 行**没有 `lock` 列**，只有 12 个字段。
  解析器要按字段数同时接受两种：v1 = 12 字段，v2 = 13 字段。`touch_telemetry.py` 已经这么做，
  用例见 `firmware/tools/test_touch_telemetry.py`（`python3 -m unittest firmware/tools/test_touch_telemetry.py`）。
- 采样约 200 Hz（`TOUCH_TELEMETRY_PERIOD_MS`，默认 5 ms）
- ⚠️ `ms` 是固件里那个**轮询式**毫秒计数（`LED_Millis()` 只在被调用时收一次 tick），
  主循环被 ADC 阻塞时会丢 tick，所以它**比墙上时间慢**，只保证单调递增。
  速率、时长一律以主机时间为准，脚本也是这么算的。

**读数只在同一行 `cfg` 之间可比**，把 cfg 一起贴回来。

## 5. 本板实测（2026-10-25，慢头部窗 + 默认胸/裙窗）

静止噪声（每读数 20 次平均）：裙 σ0.3 / 胸 σ0.4 / 头 σ4.5 counts——**几乎没有噪声**，
所以"灵敏度不够"不是阈值问题，也不是噪声问题。

压力扫描（`--ramp`，每秒中位数）：

| 按的部位 | 本人 | 胸 | 裙 | 头 |
|---|---|---|---|---|
| 胸（轻） | 胸 +1123 | — | 0 | 0 |
| 胸（重） | 胸 +1436 | — | **+1645** | +835 |
| 头（全程） | 头 **−127 … −289** | +14 … +60 | +42 … +93 | — |

两条结论：

1. **头是负向响应的**：重按时 delta 稳定在 −200 量级，而判定原来是 `delta > 阈值`，
   所以越用力按越不触发。按 `|delta|` 判定（`TOUCH_POLARITY_EITHER`）两种按法都能触发。
2. **重按胸时裙比胸还大**（1645 vs 1436），仲裁要求领先 1.5 倍，于是**重按起手那一下**
   会被判成整手干扰、什么都不触发。已经起手的不受影响：胸的 angry 是电平锁存
   （`SetAngry(touch_active[CHEST])`），轻按起手后再加重照常保持。
   这是与头部无关的独立问题，改头的时候别顺手改它。

按第 1 条改成 `|delta|`（头部阈值 80、窗口 239.5 周期 / 800 循环）后已上机确认
**轻按、重按都能稳定切亮度**；这些值现在是源码默认值，直接烧
`firmware/build/cirno_lights_touch.bin` 即可（当初验收用的临时实验镜像已被
`firmware/build.sh` 清掉，不需要也不应该再找它）。

## 6. 它测不到什么

- 手指面积、湿度、是否隔着胶带——这些都是读数的一部分，两次按法不同就会差
- 它调的是 `Touch_Input_Poll()`，不经过 `Touch_Input_Service()` 的动作后空白窗（`TOUCH_ACTION_BLANK_MS`）。运行镜像里那次空白只会让按压更短，不会让 delta 更大，所以按这里的数拟合阈值是安全的（偏保守）。
