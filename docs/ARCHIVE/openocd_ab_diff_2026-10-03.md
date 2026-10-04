# 【已归档】A/B 固件比对报告：为什么 openocd 在本仓库探针上过不了 target examination

> ## ⚠️ 已归档，不可作为当前结论
>
> **本报告的标题前提已被推翻。** 2026-10-04 实测：OpenOCD 在本探针上
> **5/5 `init` + target examination 通过**，且 **`program` + `verify` + `reset` PASS**
> （`** Verified OK **`，0 Error / 0 Warning）。见 [`docs/BENCH_LOG.md`](../BENCH_LOG.md) 实验 #7、#8。
>
> 因此：
> - **§3 的「建议 1」（回退 `DAP_SWJ_Sequence` 方向管理）已被实测证伪** —— 该方向管理是正确的，
>   代码现保留在 `firmware/cmsis_dap/DAP.c` 的 `DAP_SWJ_Sequence` 内（提交 `1676642` 恢复）。
> - **§P3 / P4（传输层承载能力 = openocd 失败主因，标注置信度 ~85%）是当时的假设，未经验证。**
>   openocd 现已 5/5 通过，这些差异不再是阻塞项。
> - §P1 / P2 的**代码比对结论仍然成立**（命令层与中断上下文两边功能等价）。
>
> 保留本报告的价值在于记录静态比对方法，**不是结论**。
> 当前状态见 [`docs/CURRENT_STATE.md`](../CURRENT_STATE.md)。

- **A（本仓库）** = `firmware/`（CH32V208 ReimuMoePCB DAPLink）
- **B（参考）** = `docs/ref/CherryDAP`（[cherry-embedded/CherryDAP](https://github.com/cherry-embedded/CherryDAP)，**Apache-2.0**，见该目录 `LICENSE`）
- 日期：2026-10-03
- 范围：**只做静态代码比对，不改任何代码。**
- 归档日期：2026-10-04（仅新增归档声明并订正许可类型，实验内容未改写）

---

## 0. 一句话结论

**CMSIS-DAP 命令层（`DAP.c`）和 SWD 位时序层（`SW_DP.c`）两边功能等价 —— 这条排查方向可以关掉。**
真正存在的结构性差异全部在**传输层的「在途命令承载能力」**上：

| | A | B |
|---|---|---|
| 请求侧每轮处理条数 | **1 条**（v2 是单槽邮箱，v1 每轮 pop 一次） | **排空整个队列**（`while` 循环） |
| 响应侧每轮发送条数 | **1 条** | 每处理 1 条请求就尝试发 1 条 |
| 队列满时的行为 | **静默丢弃该命令包**（只记计数） | **停止 arm OUT 端点** → USB NAK → 主机重试（无损背压） |
| `DAP_PACKET_SIZE` | **64** | **512** |
| ⇒ openocd 每批 `DAP_Transfer` 的传输数 | **12** | **101** |

**置信度：**
- 「差异类别 = 传输层吞吐/承载能力」：**高（~85%）** —— 逐行证实，见 §3。
- 「这一项就足以解释 examination 失败」：**低（~30%）** —— 见 §1 的诚实说明。
- 剩下未解释的缺口是**有状态的、在 SWD 层**，不是 USB 层。这条必须靠实测继续收敛，不能靠推理。

---

## 1. 必须先说清的一个反证（否则下面会被误读成"已结案"）

openocd 在 A 上读到 `Packet Count = 1`，于是 `cmsis_dap_handle->packet_count = 1`
（`cmsis_dap.c:1202`、`1236`，`MIN(MAX_PENDING_REQUESTS=3, 1) = 1`）。

而 openocd 的批处理循环是：

```c
// cmsis_dap.c:915-928
static int cmsis_dap_swd_run_queue(void)
{
    if (pending_fifo_block_count)
        cmsis_dap_swd_read_process(cmsis_dap_handle, 0);      // 非阻塞
    cmsis_dap_swd_write_from_queue(cmsis_dap_handle);          // 写一批
    while (pending_fifo_block_count)
        cmsis_dap_swd_read_process(cmsis_dap_handle, LIBUSB_TIMEOUT_MS); // 阻塞等
    ...
}
```

**`packet_count == 1` 时这是严格同步的：一条命令写进去，阻塞等应答（6000 ms，`libusb_helper.h:26`），再写下一条。**

所以：

> **「A 只能承载 1 条」这个事实本身，不足以让 openocd 失败。**
> 传输层的丢包路径在 packet_count=1 下**根本不会被触发**（主机不会在应答回来之前发第二条）。

这直接推翻了「把 `DAP_PACKET_COUNT` 调大就能修好」这条路线的理论依据 ——
也解释了为什么之前把它改成 4 之后 pyocd 反而一起坏了（pyocd 会真的发第二条，被 A 丢掉）。

**结论：真正的病因仍然是有状态的。§3 的差异解释了「为什么 openocd 在 A 上格外吃力（往返次数 8 倍）」和「为什么 A 一旦进入坏状态就没有背压来自愈」，但它不解释「为什么单独重放那批 5 项是成功的」。**

---

## 2. 逐项证据表

### P1 ✅【已比对，一致】`DAP.c` 命令层功能等价

`diff -u docs/ref/CherryDAP/DAP/Source/DAP.c firmware/cmsis_dap/DAP.c` 全量差异只有 4 类：

| 差异 | 位置 | 性质 |
|---|---|---|
| 去 CJTAG（`DAP_CJTAG`、`PORT_CJTAG_SETUP`、`DAP_PORT_CJTAG`、`info[1]` bit1、JTAG 分支） | 多处 | A 删掉了 CJTAG（A `DAP_config.h` `DAP_JTAG=0`），**无功能影响** |
| `for (; request_count != 0U; request_count--)` → `while (request_count != 0) { request_count--; }` | `DAP.c:733-734`、`915-917`、`1009-1011` | 语义完全等价 |
| `Set_Clock_Delay` 由 `__attribute__((weak))` 改为 `static` | `DAP.c:61` | 无影响 |
| A 删掉了 `DAP_SWJ_Clock` 里的 `(void)delay;` | `DAP.c:409` | `uint32_t delay;` 声明后从不 set 也不读。功能无影响，但若开 `-Wunused-variable -Werror` 会编不过 |

**逐函数核对结果（全部一致）：**

| 函数 | A | B | 结论 |
|---|---|---|---|
| `DAP_SWJ_Pins` | `DAP.c:302-392` | `DAP.c:321-411` | **逐字节相同**（`[value][select][wait:4]` 顺序、`wait` 轮询、返回值 `(6U<<16)|1U`） |
| `DAP_SWJ_Clock` | `DAP.c:406-432` | `DAP.c:425-451` | 一致 |
| `DAP_SWJ_Sequence` | `DAP.c:434-471` | `DAP.c:453-491` | **返回值一致**（`count=(count+7)>>3; return ((count+1U)<<16)\|1U`）；只有方向管理不同，见 P6 |
| `DAP_SWD_Configure` | 同源 | 同源 | 一致（`turnaround=(value&3)+1`，`data_phase=(value&4)?1:0`） |
| `DAP_SWD_Sequence` | 同源 | 同源 | 一致 |
| `DAP_Transfer` / `DAP_TransferBlock` / `DAP_TransferConfigure` / `DAP_WriteABORT` | 同源 | 同源 | 一致 |
| `DAP_ProcessCommand` 的 case 分支表 | 20 个 case | 20 个 case + `ID_DAP_UART_*`×2 | A 少 2 个 UART case（`DAP_UART=0`，不可达） |
| `DAP_TransferAbort` 置位/清零点 | 各 Transfer 入口清零、ISR 置位 | 同 | **结构一致** |
| `ID_DAP_ExecuteCommands` (0x7F) | `DAP.c:1798` | `DAP.c:2015` | 一致 |
| `ID_DAP_TransferBlockTransfer` | **两边都没有实现** | 同 | A 的 `DAP.c` 里只在注释中出现（`:457`）。openocd v2 bulk 走 `DAP_Transfer` 批，不依赖它 |
| `ID_DAP_QueueCommands` (0x7E) | **A 没有**（落 `default:` 回 `ID_DAP_Invalid`） | **B 有**（`dap_main.c:553` 改写成 0x7F） | 真实能力缺口，但 openocd 不发 0x7E（已 grep 确认），**与本 bug 无关** |

**⇒ 「SWD 协议层 / CMSIS-DAP 命令层写错了」这条线可以彻底关掉。**

---

### P2 ✅【已比对，一致】中断上下文 —— 两边都在主循环执行 DAP 命令

| | A | B |
|---|---|---|
| `DAP_ExecuteCommand` 调用点 | `usb_dap_native_runtime.c:278`（ctrl）、`:296`（v1）、`usb_dap_v2.c:178`（v2） | `dap_main.c:569` |
| 所在函数 | `DAP_Native_Runtime_Service()` / `USB_DAP_V2_Service()` | `chry_dap_handle()` |
| 谁调用 | `usb_dap_native_runtime_main.c:188` / `:195`，在 `while (1)` 里 | `projects/HSLink-Lite/main.c:196`，在 `while (1)` 里 |

**A 侧唯一开启的中断**：`NVIC_EnableIRQ(USBFS_IRQn)`（`usb_hid_probe_device.c:269`）。
SysTick 是**纯轮询**：`led_animation.c:399` 只设 `CIRNO_SYSTICK_STRE | CIRNO_SYSTICK_STE`，**没有 STIE**，不产生中断。

**⇒ 「SWD bit-bang 在中断里跑、被更高优先级中断打断时序」这个假设排除：**
1. 两边完全同构（都在主循环）；
2. A 的 SWD half-period 在 100 kHz 下约 864 个 CPU 周期，而 USB ISR 的一次 EP3 OUT 处理只是几十周期 + `memcpy` 64 字节，**余量远大于打扰**。
3. 反倒是 A 独有的另一个问题：**WS2812 的 bit-bang（`ws2812.c:33-58`，800 kHz，1 bit = 120 个 CPU 周期）会被 USB ISR 破坏** —— 这是 LED 的缺陷，与 SWD 无关，但顺带说明 A 的 WS2812 早就在被 USB 中断干扰。

---

### P3 ⭐【差异，代码证实】传输层的「在途命令承载能力」

#### 3a. 请求侧：A 每轮 1 条，B 排空整个队列

**A — v2（openocd 实际走的就是这条，`VID:PID=0x1a86:0x8019` CMSIS-DAPv2）**

```c
// firmware/dap/usb_dap_v2.c:78-86  —— USB ISR 上下文
if (v2_rx_ready)
{
    /* The main loop has not consumed the previous command yet. Dropping is
     * the right answer ... */
    v2_dropped++;
    return;                                  // <== 静默丢弃
}
```

```c
// firmware/dap/usb_dap_v2.c:162-197 —— 主循环
if (!v2_rx_ready) { v2_send(); return; }      // <== 单槽，早退
len = v2_rx_len;
memcpy(req, v2_rx, len);
...
ret = DAP_ExecuteCommand(req, v2_tx);
```

**v2 根本没有队列** —— 只有一个 flag（`v2_rx_ready`）+ 一个 buffer（`v2_rx`）。承载深度 = **1**。

**A — v1（HID）**

```c
// firmware/dap/usb_dap_native_runtime.c:110-113  —— USB ISR
if (dap_rt_ring_push(&dap_rt_req, buf, len) == 0)
{
    dap_rt_req_dropped++; /* queue full: drop, EP1 is re-armed regardless */
}
```

```c
// firmware/dap/usb_dap_native_runtime.c:292  —— 主循环
if (dap_rt_ring_pop(&dap_rt_req, req, &len))    // <== 单次 if，不是循环
{
    ...
    ret = DAP_ExecuteCommand(req, resp);
}
```

`DAP_RT_SLOTS = 4`（`:29`）的 SPSC 环形用 head/tail 且牺牲一格，**有效容量 3**，但主循环一次只取一条。

**B**

```c
// docs/ref/CherryDAP/dap_main.c:545-604
void chry_dap_handle(void)
{
    while (USB_RequestCountI != USB_RequestCountO) {     // <== 排空整个队列
        ...
        USB_RespSize[USB_ResponseIndexI] =
            (uint16_t)DAP_ExecuteCommand(USB_Request[USB_RequestIndexO],
                                         USB_Response[USB_ResponseIndexI]);
        ...
    }
}
```

队列是 `static USB_Request[DAP_PACKET_COUNT][DAP_PACKET_SIZE]`（`dap_main.c:328-330`），**静态数组 + 单调递增的 `uint16_t` 索引配对（`CountI`/`CountO`），不是取模环形**。

#### 3b. 响应侧：A 每轮 1 条，B 每条请求都尝试发

```c
// A, usb_dap_native_runtime.c:175-193
static void dap_rt_send_pending(void)
{
    if (USBFS_Endp_Busy[DEF_UEP2]) return;      // 上一条还在飞
    if (dap_rt_ring_pop(&dap_rt_resp, resp, &len) == 0) return;   // <== pop 一条就 return
    ...
}
```

```c
// A, usb_dap_v2.c:114-133  v2_send()：一次一条，且 USBFS_Endp_Busy[DEF_UEP4] 时早退
```

```c
// B, dap_main.c:592-603  —— 在 while 循环体内
if (USB_ResponseIdle) {
    if (USB_ResponseCountI != USB_ResponseCountO) {
        n = USB_ResponseIndexO++;
        USB_ResponseCountO++;
        USB_ResponseIdle = 0U;
        usbd_ep_start_write(0, DAP_IN_EP, USB_Response[n], USB_RespSize[n]);  // <== 立刻发下一条
    }
}
```

**⇒ 请求侧吞吐：A = 1/轮，B = 队列深度/轮（8）。响应侧吞吐：A = 1/轮，B = 1/请求。**

#### 3c. 溢出策略：这是最关键的一条

| | A | B |
|---|---|---|
| 队列满 | **丢弃该命令包**，只 `++dropped` 计数，**端点照样重新 arm**（`usb_dap_native_runtime.c:112`、`usb_dap_v2.c:84`） | **不再 arm** `DAP_OUT_EP`，让 USB 层 NAK（`dap_main.c:393-397`） |
| 主机感知 | **无感知**。命令凭空消失，主机阻塞等应答直到超时 | **自动重试**，无损 |
| 自愈能力 | **无**。坏状态会一直坏下去 | **有** |

```c
// B, dap_main.c:393-397
if ((uint16_t)(USB_RequestCountI - USB_RequestCountO) != DAP_PACKET_COUNT) {
    usbd_ep_start_read(0, DAP_OUT_EP, USB_Request[USB_RequestIndexI], DAP_PACKET_SIZE);
} else {
    USB_RequestIdle = 1U;          // <== 背压：不再收，主机会重试
}
```

**这条直接对应 AGENTS.md 里反复出现的那一类现象**（"恢复后很快又坏"、"基准会静默失效"、"`DAP_ResetTarget` 能恢复一次，但恢复后很快又坏"）—— A 的传输层**没有任何机制让主机知道它丢过东西**，而 B 有。

---

### P4 ⭐【差异，代码证实】`DAP_PACKET_SIZE` 64 vs 512 ⇒ openocd 往返次数差 8 倍

```c
// openocd cmsis_dap.c:1203-1217
pending_queue_len = 12;
retval = cmsis_dap_cmd_dap_info(INFO_ID_PKT_SZ, &data);
if (data[0] == 2) {  /* short */
    uint16_t pkt_sz = data[1] + (data[2] << 8);
    if (pkt_sz != cmsis_dap_handle->packet_size) {
        /* 4 bytes of command header + 5 bytes per register write.
           For bulk read sequences just 4 bytes are needed per transfer,
           so this is suboptimal. */
        pending_queue_len = (pkt_sz - 4) / 5;
```

| | `DAP_PACKET_SIZE` | `pending_queue_len` |
|---|---|---|
| A | **64**（`DAP_config.h`） | `(64-4)/5 = 12` transfers/batch |
| B | **512**（`DAP/Config/DAP_config.h:96`、HSLink-Lite `:115`；`dap_main.h:31-37` 强制 HS=512 / FS=64） | `(512-4)/5 = 101` transfers/batch |

**⇒ 同一次 CoreSight ROM 表枚举（openocd target examination 要做的上百次传输），openocd 在 A 上需要发约 8 倍的 USB 往返。**

这是「少量传输正常、大量连续传输失败」的**定量放大器**：它把 A 传输层的每次单命令延迟乘以 8 暴露出来。

⚠️ **但这条不是纯固件改动**：A 的 `#error`（`usb_dap_v2.c:41-43`）把 `DAP_PACKET_SIZE` 和 FS 端点 `wMaxPacketSize` 绑死在一起，要提到 512 必须同时改 USB 端点描述符（`usb_desc.c`）。**不要把它当成一行能改的东西。**

---

### P5【数据订正】「B 报 32」这个数字与本次比对无关

```
grep -rn "DAP_PACKET_COUNT.*32" docs/ref/CherryDAP   →  无命中
```

CherryDAP 仓库里 `DAP_PACKET_COUNT` 一律是 **8**：
- `DAP/Config/DAP_config.h:102`
- `projects/HSLink-Lite/DAP_config.h:121`
- `projects/HSLink-Pro/src/DAP_config.h:112`

而 openocd 侧是 `packet_count = MIN(MAX_PENDING_REQUESTS /*=3*/, pkt_cnt)`（`cmsis_dap.c:1236`），
**8 和 32 的行为完全一样（都是深度 3）**。

⇒ 按 AGENTS.md 的记录，报 32 的是 **Horco**（`faed:4873`），不是 CherryDAP。**这个细节不影响任何结论，但建议在文档里改掉，否则下次会误导。**

---

### P6【差异，代码证实】`DAP_SWJ_Sequence` 的方向管理：A 强制上线，B 状态相关

**A（提交 `1f95d09` 加的）**

```c
// firmware/cmsis_dap/DAP.c:445,466
#if ((DAP_SWD != 0) || (DAP_JTAG != 0))
  PIN_SWDIO_OUT_ENABLE();     // <== A 独有的
  SWJ_Sequence(count, request);
  PIN_SWDIO_OUT_DISABLE();    // <== A 独有的
  *response = DAP_OK;
```

**B（与 ARM 上游逐字相同）**

```c
// docs/ref/CherryDAP/DAP/Source/DAP.c:~435
#if ((DAP_SWD != 0) || (DAP_JTAG != 0))
  SWJ_Sequence(count, request);
  *response = DAP_OK;
```

而 `SWJ_Sequence()` 本体两边完全相同，只调 `PIN_SWDIO_TMS_SET/CLR`：

```c
// 两边同源
void SWJ_Sequence (uint32_t count, const uint8_t *data) {
    ...
    if (val & 1U) { PIN_SWDIO_TMS_SET(); } else { PIN_SWDIO_TMS_CLR(); }
    SW_CLOCK_CYCLE();
```

A 的实现**只改 ODR，不改方向**：

```c
// firmware/cmsis_dap/DAP_config.h
__STATIC_FORCEINLINE void PIN_SWDIO_TMS_SET (void) { SWDIO_GPIO->BSHR = SWDIO_PIN; }
__STATIC_FORCEINLINE void PIN_SWDIO_TMS_CLR (void) { SWDIO_GPIO->BCR  = SWDIO_PIN; }
```

B 的 `IO_PORT_SWD_SETUP` 会把 SWDIO 配成输出（`projects/HSLink-Lite/SW_DP/SW_DP_IO.c:91-92`），
但 `SWD_Transfer` 结束时又 `PIN_SWDIO_OUT_DISABLE()` 变回输入。

**⇒ 精确表述：**
- **在 A 上，`DAP_SWJ_Sequence` 一定会把序列真正驱动上线**（推挽被强制打开）。
- **在 B 上，只有当引脚恰好还停在推挽输出态时才会驱动；否则线上什么都没有。**

**但这不是 openocd 失败的原因**，因为 openocd 的调用点是确定的：
- `cmsis_dap_swd_switch_seq()` 只在 **reconnect** 时被调（`adi_v5_swd.c:179`、`:326-329`），**不是每次传输**；
- 它紧跟在 `DAP_Connect`（`cmsis_dap_swd_open`，`cmsis_dap.c:1150`）之后 → **此时 A/B 引脚都是刚 `PORT_SWD_SETUP()` 过的推挽输出** → 两边序列都能上线。

**⇒ 这条差异的价值在于：它是 A/B 之间唯一一处「外部可观察行为确定不同」的 DAP 命令。**
AGENTS.md 的 `clean_ab.py` 结论「任何 `DAP_SWJ_Sequence` 之后 SWD 全灭」在 A 上是真的（推挽被强制打开，序列真的上了总线）；把同一条命令重放到 B 上**对总线毫无影响**。这是一个干净的、可复现的 A/B 判据 —— 值得用来把「序列本身有害」和「序列只是相关物」分开。

---

### P7【差异，代码证实】`SW_READ_BIT` 采样点：A 几乎紧跟下降沿，B 晚一个 `PIN_DELAY`

**B**

```c
// docs/ref/CherryDAP/DAP/Source/SW_DP.c
#define SW_READ_BIT(bit)                \
  PIN_SWCLK_CLR();                      \
  PIN_DELAY();                          \      // <== 下降沿后一个完整半周期
  bit = PIN_SWDIO_IN();                 \
  PIN_SWCLK_SET();                      \
  PIN_DELAY()
```

**A**

```c
// firmware/cmsis_dap/SW_DP.c:88-94
#define SW_READ_BIT(bit)                \
  PIN_SWCLK_CLR();                      \
  PIN_SAMPLE_DELAY();                   \      // <== SWDIO_SAMPLE_OFFSET 默认 0，循环不执行
  bit = PIN_SWDIO_IN();                 \      // <== 下降沿后 ~5 ns 立即采样
  PIN_DELAY();                          \
  PIN_SWCLK_SET();                      \
  PIN_DELAY()

// firmware/cmsis_dap/SW_DP.c:98-107
__STATIC_FORCEINLINE void PIN_SAMPLE_DELAY (void) {
  uint32_t n = SWDIO_SAMPLE_OFFSET;     // volatile 全局，默认 0
  while (n) { n--; __NOP(); }
}
```

**⇒ A 的建立时间余量严格小于 B（同标称时钟下），方向与 A 自己注释里声称的相反。**

⚠️ 这**不是**本 bug 的根因（AGENTS.md 已用 35 ns 粒度扫过整个 0~1.68 µs 窗口，全 `0b111`），但它是一条**尚未排除的、方向相反的余量劣势**，值得记下来：注释（`SW_DP.c:63-87`）声称「采样紧跟下降沿余量更大」，而 B 的实测可用实现恰恰相反。**这段注释的论证链本身需要复核。**

---

### P8【差异，非缺陷】时序常量

| 宏 | A | B | 说明 |
|---|---|---|---|
| `CPU_CLOCK` | `96000000U` | `36000000U` | 不同芯片，正常 |
| `IO_PORT_WRITE_CYCLES` | `2U` | `1U` | 不同平台，正常 |
| `DELAY_SLOW_CYCLES` | **`10U`**（`DAP_config.h`，按 RISC-V 标定过） | `3U`（`DAP/Include/DAP.h:343` 默认） | A 的标定有示波器/逻辑分析仪依据（105 kHz 实测），**不是 bug** |
| `DAP_PACKET_SIZE` | `64U` | `512U` | 见 P4 |
| `DAP_PACKET_COUNT` | `1U` | `8U` | 见 P3 |
| `DAP_DEFAULT_PORT` | `1U` | `1U` | 一致 |
| `DAP_DEFAULT_SWJ_CLOCK` | `1000000U` | `1000000U` | 一致 |
| `DAP_NRESET_ENABLE` | `1`（PA3 → R14 → H1.11） | 见项目 | A 是真实实现 |
| `DAP_SWD_SLEW_BITS` | `0x3U`（推挽 50 MHz） | `GPIO_Speed` 经 PAD_CTL | 两边都是各自平台的最高速 |
| `SWDIO` 引脚 | PB15（`CFGHR`，shift 28） | HPM `PIN_TMS` + 独立 `SWDIO_DIR` | 平台差异 |

**`DAP_NRESET_ENABLE` / `RESET_TARGET` 是 A 独有的真实实现**（`DAP_config.h` 里带一大段踩坑注释说明 `#if` 必须写在 `PORT_SWD_SETUP` 之前）。**方向是对的，不是病因。**

---

## 3. 最小改动建议（**未执行，仅建议**）

按「信息量 / 改动量」排序，每一条都是一次**可判定的 A/B 对照**，符合 AGENTS.md 的实验纪律。

### 建议 1：把 `DAP_SWJ_Sequence` 改回 B 的写法（2 行，最高信息量）

**文件**：`firmware/cmsis_dap/DAP.c`
**改什么**：删掉 `:445` 的 `PIN_SWDIO_OUT_ENABLE();` 和 `:466` 的 `PIN_SWDIO_OUT_DISABLE();`，让 A 与 B 逐字一致。

**理由**：
- 这是**唯一一处 openocd 路径上、pyocd 路径上不存在差异的 DAP 命令**（见 P6 的精确表述）。
- `1f95d09` 本身**没有修好 openocd**（AGENTS.md 原文：「但 openocd 仍然在同一个地方失败」），所以回退**不会损失任何当前能用的东西**。
- 回退后若 openocd 仍失败 → **彻底排除「序列本身」**，剩下的搜索空间收窄到 SWD 传输层。

### 建议 2：让 v2 传输层能承载 >1 条在途命令（对齐 B 的形状）

**文件**：`firmware/dap/usb_dap_v2.c`
**改什么**：
1. 把单槽 `v2_rx` / `v2_rx_ready` 换成一个 2~4 深的环形（照抄 `dap_rt_ring_push/pop`，`usb_dap_native_runtime.c:59-93`）；
2. `USB_DAP_V2_Service()`（`:162-197`）里的 `if (!v2_rx_ready)` 早退改成 **`while` 排空**，并在循环体内每轮都尝试 `v2_send()`（对齐 `dap_main.c:550-604`）；
3. 溢出时**不要丢**，改为停止 arm EP3（对齐 `dap_main.c:393-397` 的背压语义）。

**然后**：`firmware/cmsis_dap/DAP_config.h` 的 `DAP_PACKET_COUNT` 从 `1U` 改成 `4U`。

**验证闸门**（`DAP_config.h` 里已有的注释就写对了）：跑一次 openocd 后读 `USB_DAP_V2_GetDroppedPackets()`（`usb_dap_v2.c:199`），**必须为 0**；同时 pyocd 必须仍然能烧录。

⚠️ **顺序很重要**：建议 2 的 1~3 步必须**先做完并验证**，才允许改 `DAP_PACKET_COUNT`。这正是上次「改成 4 之后 pyocd 也坏了」的原因 —— 只改了声明没改兑现能力，属于虚报。

### 建议 3：给 A 的传输层加一个「丢过包」的可观测出口

**文件**：`firmware/dap/usb_dap_v2.c`、`firmware/dap/usb_dap_native_runtime.c`
**改什么**：`v2_dropped` / `dap_rt_req_dropped` 已经有计数器和 getter 了，但 openocd 跑 examination 时没人读它们。

**做法**：在 `DAP_Transfer`（`0x05`）的命令层加一个厂商命令，或者直接在 examination 失败后立刻用 `dap_probe.py` 读这两个计数器。**如果 examination 期间 `v2_dropped` 一直是 0，那 P3 整条就可以判死，不用再花时间。**

### 建议 4（不推荐现在做）：提高 `DAP_PACKET_SIZE`

虽然它是 8 倍放大器（见 P4），但 `usb_dap_v2.c:41-43` 的 `#error` 把它和 FS 端点 `wMaxPacketSize` 绑死了，要改必须同时动 `usb_desc.c` 的端点描述符和 `DEF_USB_EP3_FS_SIZE`。**在 P3 查清之前不要动。**

---

## 4. 本轮排除的方向（省得下次重走）

| 假设 | 状态 | 依据 |
|---|---|---|
| CMSIS-DAP 命令层有缺陷 | **排除** | P1，逐函数核对一致 |
| `DAP_SWJ_Pins` 字节顺序 / 引脚选择有问题 | **排除** | P1，两边逐字节相同 |
| `DAP_SWJ_Sequence` 的返回值（请求字节数）算错 | **排除** | P1，返回值两边一致 |
| `DAP_Transfer` 的 posted-read / `request_count` 语义错 | **排除** | P1，`for`→`while` 改写语义等价 |
| `DAP_TransferAbort` 置位/清零时序错 | **排除** | P1，结构一致 |
| SWD bit-bang 在中断上下文里跑 | **排除** | P2，两边都在主循环；A 只开了 `USBFS_IRQn` |
| SysTick 打断 SWD 时序 | **排除** | P2，`led_animation.c:399` 无 STIE，纯轮询 |
| `ID_DAP_QueueCommands` (0x7E) 缺失 | **排除（与本 bug 无关）** | A 无 0x7E 处理、B 有；但 openocd 从不发 0x7E（grep 确认） |
| `ID_DAP_TransferBlockTransfer` 缺失 | **排除（与本 bug 无关）** | 两边都没有；openocd v2 bulk 走 `DAP_Transfer` |
| 「`DAP_PACKET_COUNT` 太小」单独就是根因 | **排除** | P1 §1：openocd 在 packet_count=1 下严格同步，不会触发 A 的丢包路径 |
| 传输层丢包 | **未排除，但只有 packet_count>1 才会发生** | P3：A 静默丢、B 背压；需建议 3 的实测判定 |

---

## 5. 下一步（按性价比）

1. **建议 3**（成本最低，纯观测）：examination 期间 `v2_dropped` 是不是 0？这一个读数就能决定 P3 是死是活。
2. **建议 1**（2 行，判定性最强）：回退 `1f95d09` 的方向管理，让 A 与 B 逐字一致。
3. **建议 2**（工程量最大）：把 v2 做成真队列 + 背压，再诚实地调 `DAP_PACKET_COUNT`。

**并且**：在 P3 查清之前，**不要再碰 SWD 时序层**（`PIN_SAMPLE_DELAY`、`DELAY_SLOW_CYCLES`、`DAP_SWD_SLEW_BITS`）。这三个都已经被 AGENTS.md 的实测排除过（35 ns 粒度全窗口扫、下冲对照实验、示波器逐位对拍），再动它们只会重走已作废的假线索。