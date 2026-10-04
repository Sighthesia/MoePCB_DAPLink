/* uart_bridge.h - USART3 <-> CDC-ACM byte bridge
 *
 * Hardware, from the reimu netlist (Netlist_ReimuMoePCB_DAPLink_2026-09-23.txt):
 *
 *   '$H1_2' ; H1.2 R6.1        header pin 2 -> R6
 *   PB10   ; R6.2 U2.29        R6       -> PB10, chip pin 29
 *   '$H1_4' ; H1.4 R7.1        header pin 4 -> R7
 *   PB11   ; R7.2 U2.30        R7       -> PB11, chip pin 30
 *
 * R6 and R7 are 100R, so the header pins are already current-limited against a
 * mis-wired or powered target.
 *
 * PB10/PB11 are USART3's *default* alternate-function pins, so no AFIO remap is
 * needed and AFIO_PCF1 stays untouched. That is the whole reason this pair was
 * chosen over the alternatives the netlist leaves free (USART2 on PD5/PD6,
 * USART3 remapped onto PC10/PC11): those pins exist on the package but reach no
 * header on this board, whereas PB10/PB11 come out on H1.2/H1.4.
 *
 * Both directions are interrupt driven and never busy-wait. A bridge that
 * blocked on USART3_ReceiveData() would stall the CMSIS-DAP service calls in the
 * same main loop, and a bridge that busy-waited on TXE would do the same.
 */
#ifdef REIMU_CDC_VCP

#ifndef REIMU_UART_BRIDGE_H
#define REIMU_UART_BRIDGE_H

#include "ch32v20x.h"

/* Bring up GPIOB, USART3 and the interrupts. Call once, before the main loop.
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
