---
name: ch32v-irq-trap-exit
description: CH32V20x 向量表入口必须自己 `mret`——本仓库工具链忽略 WCH 的 interrupt("WCH-Interrupt-fast") 属性，vendor 的中断桥会被编成裸尾跳，板子在第一次无线电/USB 中断后立刻死（USB 枚举了但主机命令无应答、灯带停在第一帧、崩溃记录 mcause=2 且 mepc 是常量如 0xBEEF0080）。Use when a CH32V20x image dies right after bringing up the radio/BLE advertising, when adding or reviewing any *_IRQHandler/NMI_Handler/HardFault_Handler in vendor-derived sources, when writing or debugging firmware/dap/moepcb_ble_irq.c, or when the crash record shows an mcause=2 illegal instruction at a non-code address.
---

# CH32V20x：中断入口必须自己 `mret`

## 症状（什么时候想起来读这条）

- **失败线索**：镜像进广播 / 开无线电后立刻死。外部表现是「USB 已枚举，但主机命令一律无应答、
  灯带停在第一帧、空中扫不到广播」；崩溃记录里 `mcause=2`（非法指令）、
  `mepc` 是**一个不像代码地址的常量**——本仓库实测 `0xBEEF0080`
  （= `NVIC_KEY3 | (1<<7)`，`main` 为了 `NVIC_SystemReset()` 把它常驻在 `s3`）。
- **触发场景**：用本仓库工具链（PlatformIO `riscv32-esp-elf-gcc 8.4`，**不是** WCH 官方 GCC）
  编译 **vendor 源码里的中断处理函数**的任何镜像。典型名单：BLE 包里的 `ch32v20x_it.c`
  （`BB_IRQHandler`）、vendor `HAL/RTC.c`（`RTCAlarm_IRQHandler`）、vendor 的 `NMI_Handler`。
  凡是 `__attribute__((interrupt("WCH-Interrupt-fast")))` 的入口都要怀疑。

## 坑（根因）

`riscv32-esp-elf-gcc` **不实现** WCH 的 `interrupt("WCH-Interrupt-fast")` 属性：它只报
`warning: 'interrupt' attribute directive ignored` —— 而本仓库 Makefile 带 `-Wno-attributes`，
**这条警告在真实构建里根本看不见**。属性被忽略后：

```c
void BB_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void BB_IRQHandler(void) { BB_IRQLibHandler(); }   /* → j BB_IRQLibHandler，4 字节裸尾跳 */
```

- 编译器不给它存寄存器、也不给它 `mret`；而 `BB_IRQLibHandler()` 是**普通 C 函数、以 `ret` 结尾**，
  它不会替调用者退出陷阱。
- 于是第一次中断就按**被打断代码的 `ra`** 返回：陷阱帧留在栈上（`sp` 永久偏移）、
  `mstatus.MIE` 不再恢复、被抢占代码的调用者保存寄存器里是库里的值。
- 崩溃在**稍后**才显现（错位弹栈 → 跳到垃圾地址 → 非法指令），所以 `mepc` 不是犯罪现场，
  只是「被错位 `ret` 读到的常量」。这也解释了为什么带常量常驻的镜像死得干脆、
  而 vendor 自带例程只表现为时好时坏。
- 同一缺陷还有两处同形落点：vendor `HAL/RTC.c` 的 `RTCAlarm_IRQHandler`；以及
  vendor 那个**空函数体**的 `NMI_Handler`——属性被忽略后它编成 `ret`，
  于是从 NMI 返回去重跑触发 NMI 的那条指令。凡是「函数体依赖属性来正确返回」的地方都算。

## 应该怎么写

**Do** —— 入口写成裸汇编包装，自己 `mret`，与 lib 自己的 `LLE_IRQHandler`、
本仓库的 `USBFS_IRQHandler` 同形。现成实现见 `firmware/dap/moepcb_ble_irq.c`：

```c
void BB_IRQHandler(void) __attribute__((naked));
void BB_IRQHandler(void)
{
    __asm volatile(
        "addi sp, sp, -128\n"
        "sw x1, 0(sp)\n"          /* x1,x3..x31 全部存进自己的帧 */
        "call BB_IRQLibHandler\n" /* jal ra, 是普通调用，不依赖属性 */
        "lw x1, 0(sp)\n"          /* 全部恢复 */
        "addi sp, sp, 128\n"
        "mret\n");                /* 只有这里能退出陷阱 */
}
```

**Don't**

- 不要以为「`void X_IRQHandler(void){ SomeHandler(); }` + 属性」就完事——属性被忽略即裸尾跳。
- 不要指望该警告提醒你（`-Wno-attributes` 已关）；也不要为此打开 `-Wattributes`，
  因为 vendor 树里这类写法很多，警告会被淹没，用下面的闸门代替。
- 包装体里**不要**读写 `mstatus` / `MPIE`：QingKe V4 硬件入口已经存好了，自己再动会打架。
- 不要用「库里有 `ret` 就够了」推理收尾：库处理函数按普通 C 函数返回，**不负责**退出陷阱。

## 验证

1. **静态闸门（首选，构建期）**：

   ```bash
   python3 firmware/tools/check_irq_mret.py firmware/build/cirno_usb_dap_native_runtime_vcp.elf
   make -C firmware check-ble-irq     # 已构建的全部 BLE 镜像整批复核
   ```

   它按向量表逐条解析入口，要求每条都能走到 `mret`（自旋 / 复位视为合法不返回）；
   每个 BLE 镜像的 Makefile 规则也会自动跑一次。全树审计 `firmware/build/*.elf` 应为 0 处 FAIL
   （例外只有 vendor `HAL/RTC.c` 的 `RTCAlarm_IRQHandler`：本仓库无人调用 `SLEEP_Init()`，
   它进不去，按镜像显式 `--allow` 并在 Makefile 注明理由——**不要**扩大这个 allow 列表）。

2. **指令级复核**（怀疑工具本身时用非自研路径对照）：

   ```bash
   riscv32-esp-elf-nm firmware/build/<img>.elf | awk '$3=="BB_IRQHandler"'
   riscv32-esp-elf-objdump -d --start-address=0x<addr> --stop-address=0x<addr+0x84> firmware/build/<img>.elf
   # 期望：addi sp,sp,-128 … call <Lib>Handler … addi sp,sp,128 … mret
   ```

3. **上机判据（BLE 镜像，`docs/BENCH_LOG.md` 2026-10-18 的对照）**：

   ```bash
   python3 firmware/tools/ble_diag_read.py          # stage=0x14 STARTED / state=2 ADVERTISING
   python3 firmware/tools/ble_diag_read.py --fault  # kind=0 NONE（无记录）
   ```

   `heartbeat` 在两次读数之间持续增长是关键判据：修复前它停在 **11 轮**，
   修复后是百万量级。判读表见 `firmware/tools/BLE_DIAG.md`。

## 参考

- 参考实现来源：WCH BLE 例子与 `ch32v20x_it.c`，<https://github.com/openwch/ch32v20x>
  （本仓库固定 revision 见根 `AGENTS.md`）。
- 事件全记录与证据链：`docs/BENCH_LOG.md` 2026-10-18 两节（静态定位 + 上机复验读数对照）。
- 当前结论：`docs/CURRENT_STATE.md` §7.3。
