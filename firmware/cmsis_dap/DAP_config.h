/*
 * DAP_config.h - CH32V208 CMSIS-DAP configuration
 * Based on ARM CMSIS_5 CMSIS/DAP/Firmware/Config/DAP_config.h (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 *
 * Pin mapping (from Netlist_FS_2026-09-17.txt):
 *   SWCLK = U2.36 (CLK_O, via R10)
 *   SWDIO = U2.38 (DIO_O, via R12)
 *   nRESET = PA8/U2.43 via R11 to U6.6 (target reset output)
 *   DIR_O = U2.18/U6.11 - separate network, not used for target reset
 */
#ifndef __DAP_CONFIG_H__
#define __DAP_CONFIG_H__

#include "ch32v20x.h"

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

/* SWCLK on U2.36 = PB13 (CH32V208WBU6 QFN68 pinout) */
#define SWCLK_GPIO              GPIOB
#define SWCLK_PIN               GPIO_Pin_13

/* SWDIO on U2.38 = PB15 (CH32V208WBU6 QFN68 pinout) */
#define SWDIO_GPIO              GPIOB
#define SWDIO_PIN               GPIO_Pin_15
#define SWDIO_PIN_NUM           15U

/* Target nRESET is routed to U6.6 through R11 (100 ohm). */
#define RESET_GPIO              GPIOA
#define RESET_PIN               GPIO_Pin_8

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

  RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                         RCC_APB2Periph_AFIO, ENABLE);
  GPIO_ResetBits(SWCLK_GPIO, SWCLK_PIN);
  g.GPIO_Pin   = SWCLK_PIN;
  g.GPIO_Speed = GPIO_Speed_50MHz;
  g.GPIO_Mode  = GPIO_Mode_Out_PP;
  GPIO_Init(SWCLK_GPIO, &g);

  GPIO_SetBits(SWDIO_GPIO, SWDIO_PIN);
  g.GPIO_Pin  = SWDIO_PIN;
  g.GPIO_Mode = GPIO_Mode_Out_OD;
  GPIO_Init(SWDIO_GPIO, &g);

  GPIO_SetBits(RESET_GPIO, RESET_PIN);
  GPIO_InitTypeDef reset = {0};
  reset.GPIO_Pin = RESET_PIN;
  reset.GPIO_Speed = GPIO_Speed_50MHz;
  reset.GPIO_Mode = GPIO_Mode_Out_OD;
  GPIO_Init(RESET_GPIO, &reset);
}

__STATIC_INLINE void PORT_JTAG_SETUP (void) {}

__STATIC_INLINE void PORT_OFF (void) {
  GPIO_InitTypeDef g = {0};

  g.GPIO_Pin   = SWCLK_PIN | SWDIO_PIN;
  g.GPIO_Speed = GPIO_Speed_2MHz;
  g.GPIO_Mode  = GPIO_Mode_IN_FLOATING;
  GPIO_Init(SWCLK_GPIO, &g);

  g.GPIO_Pin = RESET_PIN;
  GPIO_Init(RESET_GPIO, &g);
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
  if (bit) SWDIO_GPIO->BSHR = SWDIO_PIN;
  else     SWDIO_GPIO->BCR  = SWDIO_PIN;
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT_ENABLE (void) {
  /* PB15: CFGHR MODE15=push-pull output (0x3), CNF15=00 */
  volatile uint32_t *cfgh = &SWDIO_GPIO->CFGHR;
  uint32_t shift = (SWDIO_PIN_NUM - 8U) * 4U;
  *cfgh = (*cfgh & ~(0xFU << shift)) | (0x3U << shift);
}

__STATIC_FORCEINLINE void PIN_SWDIO_OUT_DISABLE (void) {
  /* PB6: floating input, CNF=01 MODE=00 */
  volatile uint32_t *cfgh = &SWDIO_GPIO->CFGHR;
  uint32_t shift = (SWDIO_PIN_NUM - 8U) * 4U;
  *cfgh = (*cfgh & ~(0xFU << shift)) | (0x4U << shift);
}

/* --- nRESET -------------------------------------------------------------- */

__STATIC_FORCEINLINE uint32_t PIN_nRESET_IN (void) {
  return (RESET_GPIO->INDR & RESET_PIN) ? 1U : 0U;
}

__STATIC_FORCEINLINE void PIN_nRESET_OUT (uint32_t bit) {
  if (bit) {
    GPIO_SetBits(RESET_GPIO, RESET_PIN);
  } else {
    GPIO_ResetBits(RESET_GPIO, RESET_PIN);
  }
}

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
}

__STATIC_INLINE uint8_t RESET_TARGET (void) {
  PIN_nRESET_OUT(0U);
  for (volatile uint32_t delay = 0U; delay < 96000U; ++delay) {
    __NOP();
  }
  PIN_nRESET_OUT(1U);
  return 1U;
}

#endif /* __DAP_CONFIG_H__ */
