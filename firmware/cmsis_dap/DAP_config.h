/*
 * DAP_config.h - CH32V208 CMSIS-DAP configuration
 * Based on ARM CMSIS_5 CMSIS/DAP/Firmware/Config/DAP_config.h (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 *
 * Pin mapping. Measured on the bench on 2026-09-28, not inferred: driving each
 * pin to a static level through the firmware makes the matching H1 pad follow
 * exactly, with zero transitions, and a real DAP transaction puts a clean clock
 * on H1.7 and one data pulse per 110-clock frame on H1.9. The result settles a
 * disagreement between the two netlists:
 *
 *   default (this board)  SWCLK = U2.36/PB13 (CLK_O, via R10)
 *                         SWDIO = U2.38/PB15 (DIO_O, via R12)
 *                         What Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt wires
 *                         to H1.7 and H1.9. Confirmed by measurement. Package
 *                         pins per the CH32V208 datasheet: PB12=35 PB13=36
 *                         PB14=37 PB15=38, PA13/SWDIO=48.
 *
 *   -DSWD_PINS_REIMU     SWCLK = U2.21/PA5 (CLK_O, via R10)
 *                         SWDIO = U2.23/PA7 (DIO_O, via R12)
 *                         What Netlist_ReimuMoePCB_DAPLink_2026-09-23.txt routes
 *                         this way. Only for the reimu branch, where U2.21/U2.23
 *                         are the real thing. On this board they are unconnected
 *                         single-pin nets, so this pair reaches nothing.
 *
 *   WS2812 data = PA2/U2.16 through the Cirno external connection
 *   Target nRESET is not connected; U2.8/NRST resets this MCU only.
 */
#ifndef __DAP_CONFIG_H__
#define __DAP_CONFIG_H__

#include "ch32v20x.h"
#include "ws2812.h"

/* CMSIS-style inline macros (WCH core_riscv.h uses RV_STATIC_INLINE) */
#ifndef __STATIC_INLINE
#define __STATIC_INLINE      static inline
#endif
#ifndef __STATIC_FORCEINLINE
#define __STATIC_FORCEINLINE __attribute__((always_inline)) static inline
#endif

/* RISC-V build: force the plain-C PIN_DELAY_SLOW branch in DAP.h
 * (upstream non-__CC_ARM branch emits ARM 'subs' assembly) */
#define __CC_ARM 1

/* CPU runs at 96 MHz (HSE 32MHz x PLL) */
#define CPU_CLOCK               96000000U
#define IO_PORT_WRITE_CYCLES    2U

/* Calibrated on the bench, not the vendor default.
 *
 * DAP.h ships DELAY_SLOW_CYCLES = 3, the cost of one PIN_DELAY_SLOW iteration
 * on an ARM core with a register-resident loop counter. Here the counter is a
 * volatile in memory, so each iteration costs about 18 cycles instead: load,
 * store, decrement, branch, nop. DAP_Set_Clock_Delay() divides the half-period
 * by this constant, so a three-fold error here makes every DAP_SWJ_Clock
 * request come out that much slower than the host asked for.
 *
 * Measured at H1.7 with a logic analyzer (requested -> actual):
 *   before this change: 100 kHz -> 32.8 kHz, 500 kHz -> 154 kHz,
 *                        1 MHz -> 286 kHz, 4 MHz -> 1.0 MHz
 *   after:               100 kHz -> 105 kHz, 500 kHz -> 444 kHz,
 *                        1 MHz -> 800 kHz, 4 MHz -> 2.0 MHz
 * The before set fits period = 0.244us + clock_delay * 0.189us, which is the
 * ~18 cycles per iteration this constant divides down to.
 *
 * Running slower than requested is safe for a target, which is why this went
 * unnoticed, but a host that asks for 1 MHz and got 286 kHz was 3.5x slower
 * than it paid for. The remaining gap at 1 MHz is CMSIS-DAP's integer
 * quantisation of the delay loop, not a calibration error: the steps are too
 * coarse to land on 1.0 us. The ceiling on this port is about 2 MHz, where the
 * GPIO writes themselves take 48 cycles per bit and no constant helps.
 */
#define DELAY_SLOW_CYCLES       10U

#define DAP_SWD                 1
#define DAP_JTAG                0
#define DAP_JTAG_DEV_CNT        0U
#define DAP_DEFAULT_PORT        1U
#define DAP_DEFAULT_SWJ_CLOCK   1000000U

#define DAP_PACKET_SIZE         64U

/* Packet Count 通过 DAP_Info(0xFE) 报给主机，主机据此决定流水线深度。
 *
 * 2026-10-03：原来是 1。实测 openocd 读到 1 就只发一条等应答
 * （日志原文 "CMSIS-DAP: Packet Count = 1" / "Allocating FIFO for 1 pending
 * packets"），于是 openocd 在 target examination 阶段的上百次 SWD 传输
 * 全部退化成串行往返 —— 每笔单看都是对的，整体却过不去，examination
 * 失败、halt/program/mrw 随之全部不可用。
 * 对照：Horco 报 32，openocd 开 3 深度，同一套命令 examination 全过。
 *
 * 本板 SWD 是裸机 bit-bang，每次传输本身就要占很久，所以不照抄 32，
 * 先取 4 —— 够 openocd 流水，又不至于超出单次 USB 会话能吃下的量。
 *
 * ⚠️ 声明大了而实际吃不下会**真丢包**，那比慢更糟。
 * 验证判据：烧录后跑一次 openocd，读回
 * DAP_Native_Runtime_GetDroppedRequests()，**必须是 0**。
 */
/* 2026-10-03：试过改成 4（让 openocd 开流水线），**结果 pyocd 也坏了** ——
 * 连DPIDR 都读不到，`dap init` 直接 `cannot read IDR`。
 *
 * 原因不是队列不够深（DAP_RT_SLOTS 就是 4），而是**收发速率不对称**：
 * 请求侧一次能积压 4 条，响应侧 dap_rt_send_pending() 每轮主循环只发 1 条
 * （`usb_dap_native_runtime.c:184` pop 一条就返回）。主机按流水发 3 条，
 * 响应却要等三轮才发得出去，于是主机超时。
 * 报 4 等于**虚报能力**：声明了本板兑现不了的深度。
 *
 * 所以先退回 1。真正要开流水线，必须同时让响应侧一次排空 ——
 * 两者缺一不可，不能只改声明。
 */
#define DAP_PACKET_COUNT        1U

#define SWO_UART                0
#define SWO_MANCHESTER          0
#define SWO_BUFFER_SIZE         512U
#define SWO_STREAM              0

#define TIMESTAMP_CLOCK         0U

#define DAP_UART                0
#define DAP_UART_DRIVER         0
#define DAP_UART_USB_COM_PORT   0

#define TARGET_FIXED            0

/* --- GPIO helpers ------------------------------------------------------- */

/* --- SWD pin pair -------------------------------------------------------- */

/* The cirno pair is the default because it is what this board is, and that was
 * measured rather than assumed. SWD_PINS_CIRNO is accepted too, so a build line
 * can state the intent explicitly instead of leaning on the default. */
#if defined(SWD_PINS_REIMU)
#define SWCLK_GPIO              GPIOA
#define SWCLK_PIN               GPIO_Pin_5
#define SWCLK_PIN_NUM           5U
#define SWDIO_GPIO              GPIOA
#define SWDIO_PIN               GPIO_Pin_7
#define SWDIO_PIN_NUM           7U
#define SWD_GPIO_CLOCKS         (RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO)
#else
#define SWCLK_GPIO              GPIOB
#define SWCLK_PIN               GPIO_Pin_13
#define SWCLK_PIN_NUM           13U
#define SWDIO_GPIO              GPIOB
#define SWDIO_PIN               GPIO_Pin_15
#define SWDIO_PIN_NUM           15U
#define SWD_GPIO_CLOCKS         (RCC_APB2Periph_GPIOB | RCC_APB2Periph_AFIO)
#endif

/* The DIO direction switch has to reach the right half of the GPIO config
 * register: pins 0-7 live in CFGLR, 8-15 in CFGHR. With the default pair
 * (PB15) that difference decides whether the pin ever becomes an output. */
#if (SWDIO_PIN_NUM < 8U)
#define SWDIO_CFG_REG           SWDIO_GPIO->CFGLR
#define SWDIO_CFG_SHIFT()       (SWDIO_PIN_NUM * 4U)
#else
#define SWDIO_CFG_REG           SWDIO_GPIO->CFGHR
#define SWDIO_CFG_SHIFT()       ((SWDIO_PIN_NUM - 8U) * 4U)
#endif

__STATIC_INLINE uint8_t DAP_GetVendorString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetProductString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetSerNumString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetTargetDeviceVendorString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetTargetDeviceNameString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetTargetBoardVendorString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetTargetBoardNameString (char *str) {
  (void)str; return 0U;
}
__STATIC_INLINE uint8_t DAP_GetProductFirmwareVersionString (char *str) {
  (void)str; return 0U;
}

/* --- nRESET 配置（必须定义在 PORT_SWD_SETUP 之前）----------------------
 *
 * PA3 -> R14 -> H1.11，netlist 里叫 DIR_O，是 H1 上唯一空着的复位通路。
 * 这条线原先没接目标，2026-09-30 用户把目标的 NRST 接到 H1.11 之后，
 * connect-under-reset 才成为可能 —— 而那正是「调试口不应答」的标准解法：
 * 目标停在复位态时 DP 仍然活着，进了低功耗或者调试域掉了就只能靠这个拉回来。
 *
 * DAP_NRESET_ENABLE 置 0 就退回原来的空桩行为，方便没接复位线时编译对照。
 * 开关必须是独立的数字：GPIOA 是指针宏，不能拿来做 #if 的条件。
 *
 * **定义位置有坑，踩过一次**：这组宏原先放在下面的「--- nRESET ---」段里，
 * 而 PORT_SWD_SETUP 在它上面。预处理器按顺序处理，PORT_SWD_SETUP 里那句
 * `#if (DAP_NRESET_ENABLE != 0)` 看到的是尚未定义的标识符，当成 0，**整段
 * GPIO_Init 被丢掉了**。表现是：PIN_nRESET_OUT 照样编译（它在自己的 #if 之后），
 * BSHR/BCR 照样写成功，DAP_ResetTarget 照样返回 1 —— 但 PA3 一直是输入态，
 * 引脚读回永远是 1，示波器上那条线钉在 3.33 V 不动。
 * 「写寄存器成功」根本不能证明引脚被配成了输出。
 */
#define DAP_NRESET_ENABLE       1
#define DAP_NRESET_GPIO         GPIOA
#define DAP_NRESET_PIN          GPIO_Pin_3
#define DAP_NRESET_GPIO_CLOCKS  RCC_APB2Periph_GPIOA

/* 目标复位脉冲时长。ARM 的约定是至少 20 ms；H7 复位后要等内部电源稳定，
 * 这里给足 25 ms 再释放。
 *
 * 延时自己实现：运行镜像的源文件清单里没有 debug.c，Delay_Ms 链不上。
 * 这个循环在 96 MHz 下的实际宽度要用示波器在 H1.11 上量，别照着注释里的
 * 估计值当真值。 */
#define DAP_NRESET_ASSERT_MS    25U

__STATIC_INLINE void DAP_DelayMs (uint32_t ms) {
  volatile uint32_t n;
  while (ms--) {
    n = 24000U;
    while (n--) {
    }
  }
}

/* --- Port setup --------------------------------------------------------- */

/* Output slew rate for SWCLK/SWDIO, expressed as the raw CFG nibble.
 *
 * CH32V20x does NOT use the STM32F1 nibble order. From the SDK's GPIO_Init:
 *
 *     currentmode = GPIO_Mode & 0x0F;
 *     if (GPIO_Mode & 0x10) currentmode |= GPIO_Speed;
 *
 * so the nibble is CNF in bits [1:0] plus the GPIOSpeed_TypeDef ordinal in bits
 * [3:2], and the speed field is only merged for modes with bit4 set. With
 * GPIO_Speed_10MHz=1, GPIO_Speed_2MHz=2, GPIO_Speed_50MHz=3:
 *
 *     0x0 analog input   0x2 push-pull 2 MHz   0x3 push-pull 50 MHz
 *     0x4 input floating 0x8 input + pull-up/down (pull direction = ODR)
 *
 * PIN_SWDIO_OUT_ENABLE writes the nibble directly instead of going through
 * GPIO_Init, so it has to spell the value out itself -- and 0x0 is NOT "slow
 * push-pull", it is analog input. Getting that wrong silences SWDIO entirely,
 * the symptom is indistinguishable from "target not answering", and because
 * DAP_Connect is only sent once per session, the pin stays analog for every
 * transfer after the first. That happened; the capture came back dead and the
 * 60/60 reading from that build is void.
 *
 * Left at 0x3, the value this has always had. 2 MHz is a one-constant change,
 * but it is a weak hypothesis -- our 4.60 V pk-pk overshoot measured the same as
 * the XRDAP's, so slew is evidently not what separates a working probe from this
 * one. Do not spend a flash on it before the waveform comparison: comparing
 * against a probe that is known-good tells you more than another knob.
 */
#define DAP_SWD_SLEW_BITS       0x3U        /* push-pull, 50 MHz */
#define DAP_SWD_GPIO_SPEED      GPIO_Speed_50MHz

__STATIC_INLINE void PORT_SWD_SETUP (void) {
  GPIO_InitTypeDef g = {0};

  RCC_APB2PeriphClockCmd(SWD_GPIO_CLOCKS, ENABLE);
  GPIO_ResetBits(SWCLK_GPIO, SWCLK_PIN);
  g.GPIO_Pin   = SWCLK_PIN;
  g.GPIO_Speed = DAP_SWD_GPIO_SPEED;
  g.GPIO_Mode  = GPIO_Mode_Out_PP;
  GPIO_Init(SWCLK_GPIO, &g);

  GPIO_SetBits(SWDIO_GPIO, SWDIO_PIN);
  g.GPIO_Pin   = SWDIO_PIN;
  g.GPIO_Speed = DAP_SWD_GPIO_SPEED;
  g.GPIO_Mode  = GPIO_Mode_Out_PP;
  GPIO_Init(SWDIO_GPIO, &g);

#if (DAP_NRESET_ENABLE != 0)
  /* nRESET 上电必须是「已释放」= 高。NRST 是低有效，目标板自己有上拉；
   * 这里若留低，等于上电就把目标按在复位里，等于没有复位线。 */
  RCC_APB2PeriphClockCmd(DAP_NRESET_GPIO_CLOCKS, ENABLE);
  GPIO_SetBits(DAP_NRESET_GPIO, DAP_NRESET_PIN);
  g.GPIO_Pin   = DAP_NRESET_PIN;
  g.GPIO_Speed = GPIO_Speed_2MHz;
  g.GPIO_Mode  = GPIO_Mode_Out_PP;
  GPIO_Init(DAP_NRESET_GPIO, &g);
#endif

}

__STATIC_INLINE void PORT_JTAG_SETUP (void) {}

__STATIC_INLINE void PORT_OFF (void) {
  GPIO_InitTypeDef g = {0};

  g.GPIO_Pin   = SWCLK_PIN | SWDIO_PIN;
  g.GPIO_Speed = GPIO_Speed_2MHz;
  g.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
  GPIO_Init(SWCLK_GPIO, &g);

}

/* --- SWCLK/TCK ----------------------------------------------------------- */

__STATIC_FORCEINLINE uint32_t PIN_SWCLK_TCK_IN (void) {
  return (SWCLK_GPIO->INDR & SWCLK_PIN) ? 1U : 0U;
}

__STATIC_FORCEINLINE void PIN_SWCLK_TCK_SET (void) {
  SWCLK_GPIO->BSHR = SWCLK_PIN;
}

__STATIC_FORCEINLINE void PIN_SWCLK_TCK_CLR (void) {
  SWCLK_GPIO->BCR = SWCLK_PIN;
}

/* --- SWDIO/TMS ----------------------------------------------------------- */

__STATIC_FORCEINLINE uint32_t PIN_SWDIO_TMS_IN (void) {
  return (SWDIO_GPIO->INDR & SWDIO_PIN) ? 1U : 0U;
}

__STATIC_FORCEINLINE void PIN_SWDIO_TMS_SET (void) {
  SWDIO_GPIO->BSHR = SWDIO_PIN;
}

__STATIC_FORCEINLINE void PIN_SWDIO_TMS_CLR (void) {
  SWDIO_GPIO->BCR = SWDIO_PIN;
}

__STATIC_FORCEINLINE uint32_t PIN_SWDIO_IN (void) {
  return (SWDIO_GPIO->INDR & SWDIO_PIN) ? 1U : 0U;
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT (uint32_t bit) {
  /* The & 0x1 is load-bearing, and upstream CMSIS-DAP has it. Callers shift a
   * multi-bit word down and hand the whole thing over: `bit = request >> 0` in
   * the SWD request phase, `val >>= 1` across the 32-bit data phase, and the
   * same shift-by-one walk in SWD_Sequence. Without the mask the test becomes
   * "is the rest of the word non-zero" rather than "is this bit set", and the
   * compiler folds `request >> 0` into plain `request` because of it.
   *
   * Observed on the wire at the target's own SWDIO pin, 2026-09-28: a DP read
   * of IDCODE (request 0x0E) put 11111101 on the wire instead of 10111101, so
   * APnDP came out high and every DP read was decoded as an AP read. Measured
   * across four request bytes: 0x0E lost APnDP, 0x0C lost APnDP and RnW, while
   * 0x03 and 0x00 happened to come out right. Any read or write whose low bits
   * sit below a high bit was corrupted, and the SWD_Sequence signature byte 0xA5
   * went out as all ones for the same reason. */
  if (bit & 0x1U) SWDIO_GPIO->BSHR = SWDIO_PIN;
  else            SWDIO_GPIO->BCR  = SWDIO_PIN;
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT_ENABLE (void) {
  /* Push-pull output. Direction is released before target ACK/data. */
  volatile uint32_t *cfg = &SWDIO_CFG_REG;
  uint32_t shift = SWDIO_CFG_SHIFT();
  *cfg = (*cfg & ~(0xFU << shift)) | (DAP_SWD_SLEW_BITS << shift);
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT_DISABLE (void) {
  /* Input pull-up, CNF=10 MODE=00. The target may still pull SWDIO low. */
  SWDIO_GPIO->BSHR = SWDIO_PIN;
  volatile uint32_t *cfg = &SWDIO_CFG_REG;
  uint32_t shift = SWDIO_CFG_SHIFT();
  *cfg = (*cfg & ~(0xFU << shift)) | (0x8U << shift);
}

/* --- nRESET 引脚访问 ------------------------------------------------------
 * 引脚和开关的定义在文件上面 PORT_SWD_SETUP 那一段，理由见那里的说明。 */

#if (DAP_NRESET_ENABLE != 0)
__STATIC_FORCEINLINE uint32_t PIN_nRESET_IN (void) {
  return (DAP_NRESET_GPIO->INDR & DAP_NRESET_PIN) ? 1U : 0U;
}

/* NRST 低有效：bit=1 是释放（高），bit=0 是按住在复位（低）。 */
__STATIC_FORCEINLINE void PIN_nRESET_OUT (uint32_t bit) {
  if (bit & 1U) {
    DAP_NRESET_GPIO->BSHR = DAP_NRESET_PIN;
  } else {
    DAP_NRESET_GPIO->BCR  = DAP_NRESET_PIN;
  }
}
#else
__STATIC_FORCEINLINE uint32_t PIN_nRESET_IN (void) { return 1U; }
__STATIC_FORCEINLINE void PIN_nRESET_OUT (uint32_t bit) { (void)bit; }
#endif

__STATIC_FORCEINLINE uint32_t PIN_TDI_IN (void) { return 0U; }
__STATIC_FORCEINLINE void PIN_TDI_OUT (uint32_t bit) { (void)bit; }
__STATIC_FORCEINLINE uint32_t PIN_TDO_IN (void) { return 0U; }
__STATIC_FORCEINLINE uint32_t PIN_nTRST_IN (void) { return 1U; }
__STATIC_FORCEINLINE void PIN_nTRST_OUT (uint32_t bit) { (void)bit; }

/* --- LEDs ---------------------------------------------------------------- */

__STATIC_INLINE void LED_CONNECTED_OUT (uint32_t bit) { (void)bit; }
__STATIC_INLINE void LED_RUNNING_OUT (uint32_t bit) { (void)bit; }

/* --- Timestamp ----------------------------------------------------------- */

__STATIC_INLINE uint32_t TIMESTAMP_GET (void) { return 0U; }

/* --- Init ---------------------------------------------------------------- */

__STATIC_INLINE void DAP_SETUP (void) {
  PORT_SWD_SETUP();
  WS2812_Init();
}

__STATIC_INLINE uint8_t RESET_TARGET (void) {
#if (DAP_NRESET_ENABLE != 0)
  /* 拉低 -> 保持 -> 释放。释放之后目标自己从复位跑起来。
   * 主机随后发 connect-under-reset 序列时能在目标还在复位里就读到 DPIDR，
   * 这是调试域已掉线时唯一还能拿到读数的办法。 */
  PIN_nRESET_OUT(0U);
  DAP_DelayMs(DAP_NRESET_ASSERT_MS);
  PIN_nRESET_OUT(1U);
  DAP_DelayMs(10U);
  return 1U;
#else
  return 0U;
#endif
}

#endif /* __DAP_CONFIG_H__ */
