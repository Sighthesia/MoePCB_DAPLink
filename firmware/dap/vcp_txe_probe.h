/* vcp_txe_probe.h - see dap/vcp_txe_probe.c.
 *
 * REIMU_CDC_TXE_PROBE only.
 */
#ifdef REIMU_CDC_TXE_PROBE

#ifndef REIMU_VCP_TXE_PROBE_H
#define REIMU_VCP_TXE_PROBE_H

#include "ch32v20x.h"

/* Matches BRIDGE_RING_SIZE in uart_bridge.c. Duplicated rather than shared
 * because uart_bridge.c's copy sits inside its own #ifdef and is not visible
 * from a build that does not link the bridge. The test in tools/vcp_txe_read.py
 * pins this to the bridge's value. */
#define BRIDGE_PROBE_RING_SIZE  512U
#define BRIDGE_PROBE_RING_MASK  (BRIDGE_PROBE_RING_SIZE - 1U)

/* One report every N main-loop passes, once TXE is armed. */
#define BRIDGE_PROBE_PASSES     2000U

/* How long to keep reporting with TXE still disarmed, in main-loop passes.
 *
 * These reports are the control: if they arrive and armed reports do not, then
 * arming TXE is what stops the firmware, rather than USART1 failing to transmit.
 *
 * It is counted in passes and not in reports on purpose. The first version sent
 * four reports on four consecutive passes -- roughly 48 ms after reset -- and the
 * host does not open the port until seconds later, so EP6 had no reader and all
 * four were dropped. The image then looked exactly like a wedged firmware, which
 * is the confusion this constant exists to prevent.
 *
 * 2000000 passes is ~12 s at the measured ~165000 passes/s (from push_test: 494
 * frames in 6 s at BRIDGE_PROBE_PASSES each). Long enough that the host is
 * connected and draining well before TXE is armed, with margin for a slow open. */
#define BRIDGE_PROBE_PREARM_PASSES  2000000UL

/* Host-triggered variant: one byte written by the host starts the TXE phase.
 * It is deliberately outside the normal report payload so the existing reader
 * remains able to decode every report. */
#define TXE_TRIGGER_BYTE            0x7EU

extern void VCP_Txe_Probe_Run(void);

/* Implemented in uart_bridge.c, where the ring and the ISR actually live. */
extern void Bridge_Probe_Counters(uint32_t *isr_count, uint32_t *drained,
                                  uint32_t *err_returns,
                                  uint16_t *head, uint16_t *tail);
extern void Bridge_Probe_Push(uint8_t byte);

#endif /* REIMU_VCP_TXE_PROBE_H */
#endif /* REIMU_CDC_TXE_PROBE */
