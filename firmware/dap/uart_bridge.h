/* uart_bridge.h - USART1 <-> CDC-ACM byte bridge
 *
 * Hardware, from the cirno netlist (Netlist_CirnoMoePCB_DAPLink_2026-09-27.txt):
 *
 *   '$1N175' ; R6.1 U6.2        H1 pin 2 <- R6
 *   PA9      ; R6.2 U2.44      R6 -> PA9, chip pin 44
 *   '$1N176' ; R7.1 U6.4        H1 pin 4 <- R7
 *   PA10     ; R7.2 U2.45      R7 -> PA10, chip pin 45
 *
 * R6 and R7 are 100R, so the header pins are already current-limited against a
 * mis-wired or powered target.
 *
 * PA9/PA10 are USART1's *default* alternate-function pins -- confirmed against
 * the CH32V208 pin table, where they appear without a remap suffix while the
 * PB6/PB7 and PA12 variants carry one. So no AFIO remap is needed and AFIO is
 * deliberately left alone here: see the note in UART_Bridge_Init().
 *
 * Why this pair rather than the alternatives the netlist leaves free:
 *   USART3 on PB10/PB11  -- also a default mapping, but on the cirno board both
 *                          pins are single-ended floating nets with no header
 *                          connection at all, so the board cannot reach them.
 *   USART2 on PD5/PD6    -- free in the netlist, but likewise not routed out.
 *   UART4  on PC10/PC11  -- routed to H1.8/H1.10, but PC10/PC11 are USART3's
 *                          remapped pair and PA2 (USART2_TX) is already the
 *                          WS2812 data line, so nothing here is free either.
 *
 * Both directions are interrupt driven and never busy-wait. A bridge that
 * blocked on receive would stall the CMSIS-DAP service calls in the same main
 * loop, and a bridge that busy-waited on TXE would do the same.
 */
#ifdef REIMU_CDC_VCP

#ifndef REIMU_UART_BRIDGE_H
#define REIMU_UART_BRIDGE_H

#include "ch32v20x.h"

/* Bring up GPIOA, USART1 and the interrupts. Call once, before the main loop.
 * The UART is configured immediately, not at SET_CONFIGURATION: the point of a
 * bridge is that the target sees a live, correctly framed line as soon as the
 * probe is powered, whether or not a host has opened the port yet. */
extern void UART_Bridge_Init(void);

/* Main-loop pump. Moves bytes in both directions without blocking. */
extern void UART_Bridge_Service(void);

/* Dropped-byte counters. UART_Bridge_GetRxOverrun counts target bytes that
 * arrived with no room left in the ring; UART_Bridge_GetTxDropped counts main
 * loop passes that ended with target bytes still queued for the host. Both are
 * diagnostics only. */
extern uint32_t UART_Bridge_GetRxOverrun(void);
extern uint32_t UART_Bridge_GetTxDropped(void);

#endif /* REIMU_UART_BRIDGE_H */
#endif /* REIMU_CDC_VCP */