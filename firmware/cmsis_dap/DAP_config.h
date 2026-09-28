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
#define SWDIO_GPIO              GPIOA
#define SWDIO_PIN               GPIO_Pin_7
#define SWDIO_PIN_NUM           7U
#define SWD_GPIO_CLOCKS         (RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO)
#else
#define SWCLK_GPIO              GPIOB
#define SWCLK_PIN               GPIO_Pin_13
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

/* --- Port setup --------------------------------------------------------- */

__STATIC_INLINE void PORT_SWD_SETUP (void) {
  GPIO_InitTypeDef g = {0};

  RCC_APB2PeriphClockCmd(SWD_GPIO_CLOCKS, ENABLE);
  GPIO_ResetBits(SWCLK_GPIO, SWCLK_PIN);
  g.GPIO_Pin   = SWCLK_PIN;
  g.GPIO_Speed = GPIO_Speed_50MHz;
  g.GPIO_Mode  = GPIO_Mode_Out_PP;
  GPIO_Init(SWCLK_GPIO, &g);

  GPIO_SetBits(SWDIO_GPIO, SWDIO_PIN);
  g.GPIO_Pin  = SWDIO_PIN;
  g.GPIO_Mode = GPIO_Mode_Out_PP;
  GPIO_Init(SWDIO_GPIO, &g);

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
  /* Push-pull output (50 MHz). Direction is released before target ACK/data. */
  volatile uint32_t *cfg = &SWDIO_CFG_REG;
  uint32_t shift = SWDIO_CFG_SHIFT();
  *cfg = (*cfg & ~(0xFU << shift)) | (0x3U << shift);
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT_DISABLE (void) {
  /* Input pull-up, CNF=10 MODE=00. The target may still pull SWDIO low. */
  SWDIO_GPIO->BSHR = SWDIO_PIN;
  volatile uint32_t *cfg = &SWDIO_CFG_REG;
  uint32_t shift = SWDIO_CFG_SHIFT();
  *cfg = (*cfg & ~(0xFU << shift)) | (0x8U << shift);
}

/* --- nRESET -------------------------------------------------------------- */

__STATIC_FORCEINLINE uint32_t PIN_nRESET_IN (void) { return 1U; }
__STATIC_FORCEINLINE void PIN_nRESET_OUT (uint32_t bit) { (void)bit; }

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
  return 0U;
}

#endif /* __DAP_CONFIG_H__ */
