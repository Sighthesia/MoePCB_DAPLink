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

/* How many reports to send with TXE still disarmed. These are the control: if
 * they arrive and post-arm reports do not, the arming itself is what stops the
 * firmware. Two seconds' worth at the pass rate above is plenty and keeps the
 * host from mistaking the gap for a dead port. */
#define BRIDGE_PROBE_PREARM_PASSES 4U

extern void VCP_Txe_Probe_Run(void);

/* Implemented in uart_bridge.c, where the ring and the ISR actually live. */
extern void Bridge_Probe_Counters(uint32_t *isr_count, uint32_t *drained,
                                  uint32_t *err_returns,
                                  uint16_t *head, uint16_t *tail);
extern void Bridge_Probe_Push(uint8_t byte);

#endif /* REIMU_VCP_TXE_PROBE_H */
#endif /* REIMU_CDC_TXE_PROBE */