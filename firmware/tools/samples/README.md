# SWD 线级样本：XRDAP + STM32H750

## 这份样本是什么

同一块 STM32H750，XRDAP（`0d28:2040`）在 **OpenOCD 下**读成功：

```
Info : SWD DPIDR 0x6ba02477
Info : [stm32h7x.cpu0] Cortex-M7 r1p1 processor detected
0x20036450                                  <- DBGMCU 基址，与 AGENTS.md 基线一致
0x08000000: 20020000 08013e59 0800d06d 0800d06f
```

抓取时示波器双通道接在 target 引脚上：**C1 = SWCLK，C2 = SWDIO**，
SINGLE 触发（C1 上升沿 1.6 V），时基 1 ms/div，采样率 100 MS/s。

```bash
openocd -s /usr/share/openocd/scripts -f interface/cmsis-dap.cfg \
  -c "transport select swd" -f target/stm32h7x.cfg -c "adapter speed 100" \
  -c "init" -c "mrw 0x5C001000" -c "mdw 0x08000000 512" -c "mrw 0x5C001000" -c "shutdown"
```

## 文件

| 文件 | 通道 | 状态 |
|---|---|---|
| `xrdap_h750_swclk_100khz_c1.csv.gz` | C1 = SWCLK | ✅ **可信** |
| `xrdap_h750_swdio_100khz_c2_UNVERIFIED.csv.gz` | C2 = SWDIO | ❌ **测点未确认，不可用于判读** |

解析：

```bash
python3 firmware/tools/swd_frame_decode.py \
    firmware/tools/samples/xrdap_h750_swclk_100khz_c1.csv.gz \
    firmware/tools/samples/xrdap_h750_swdio_100khz_c2_UNVERIFIED.csv.gz
```

## C1 可信的理由

- 26940 点，−0.47 .. 3.70 V，**1070 次跨阈** —— 是有效帧，不是空帧
- 535 个上升沿，周期 **6.260 µs → 159.7 kHz**
- OpenOCD 请求的是 `adapter speed 100`。SWD 线上一个 SWD 时钟对应两个
  GPIO 时钟沿，所以观测频率约为请求值的两倍，量级对得上
- 请求字节位置在时钟 64–71 附近，与线复位 64 拍的结构吻合

## C2 不可信的理由

**读成功的事务不可能没有 ACK。** ADIv5 的 ACK `0b001` 里 bit0 是 0，
也就是 ACK 窗口上必然出现一个低脉冲。实测 C2 在第一个事务的 ACK 窗口
（时钟 73–75）**一个跳变都没有**：

| C2 下降沿 | 落在第几个时钟 | 该位置应该是 |
|---|---|---|
| 5418 µs | 66 | 请求 bit2 |
| 5449 µs | 71 | 请求 bit7 (park) |
| 5487 µs | 77 | ACK 之后 |
| **73–75** | — | **ACK 三位 —— 期望有低脉冲，实际没有** |

而且整个 C2 只有 29 个下降沿，均匀性差，位置和 64 拍线复位结构对不上。
**所以 C2 探头不在 target 的 SWDIO 数据线上。** 它测到了真实的 3.3 V
电平（不是悬空、不是空帧），但那不是 SWDIO。

在 C2 测点确认之前，**不能用这份 C2 得出任何关于 ACK 的结论**——
包括不能说"XRDAP 也不回 ACK"。C1 可以用，C2 不行。

## 抓取要点（都是踩过的坑）

1. **SINGLE + 1 ms/div**，不是 200 µs/div。100 kHz 下一次事务约 1 ms，
   窄窗口会整段错过，返回一条平线——看起来和"通道死了"完全一样。
2. **AUTO 适合判直流电平，SINGLE 适合抓突发。** 两者不能互换。
3. 读波形传 `restore_trmd:false`，读完重新设一次触发。
4. **判"这帧有没有东西"看点数**。同设置下正常是 2 万～6 万点；
   返回 0 点或只有几十点是空帧，但 CSV 格式完全正常，不报错。
5. **像素级复核**：把截图转正后，在绘图区内逐像素找轨迹颜色。
   底部状态栏的通道图标会被误认成轨迹 —— 这就是"空帧"栽跟头的地方。
6. 两路点数不同（26940 vs 35539）说明抽样密度不同。本样本里 C1 仍是
   基准，C2 的时间轴只能作粗略参考。
