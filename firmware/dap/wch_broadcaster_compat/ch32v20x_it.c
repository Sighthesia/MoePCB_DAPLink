/*
 * ch32v20x_it.c for the vendor-source compat broadcaster image
 * (`make wch-broadcaster-at2401c`).
 *
 * Copy of EVT/EXAM/BLE/Broadcaster/APP/ch32v20x_it.c from
 * https://github.com/openwch/ch32v20x, picked up through the
 * -I$(WCH_BROADCASTER_COMPAT_DIR) include path exactly like the CONFIG.h /
 * wchble.H overrides next to it, with two changes:
 *
 *  - BB_IRQHandler is *not* defined here. This image links
 *    dap/moepcb_ble_irq.c, which provides the working bridge (save the GPRs,
 *    call BB_IRQLibHandler, `mret`). The vendor body only compiles correctly
 *    with WCH's own GCC: riscv32-esp-elf-gcc does not implement
 *    `interrupt("WCH-Interrupt-fast")` and turns the bridge into a bare
 *    `j BB_IRQLibHandler`. BB_IRQLibHandler is an ordinary C function ending in
 *    `ret`, so the trap is abandoned (stack shifted by the trap frame,
 *    `mstatus.MIE` never restored) on the first baseband interrupt - the board
 *    then dies shortly after advertising starts. See
 *    firmware/tools/check_irq_mret.py and docs/BENCH_LOG.md.
 *
 *  - NMI_Handler reboots instead of returning. The vendor body is empty, so
 *    with the attribute ignored it compiles into a plain function that ends in
 *    `ret`, i.e. it would return into the instruction that raised the NMI.
 *    HardFault_Handler already reboots in the vendor source; NMI now matches.
 *
 * Keep in step with the vendor file when bumping the SDK revision.
 */
#include "ch32v20x_it.h"
#include "CONFIG.h"

/* Never-returning by construction: the toolchain ignores the vendor's
 * interrupt attribute, so neither body may fall through. */
void HardFault_Handler(void)
{
    NVIC_SystemReset();
    for (;;)
    {
    }
}

void NMI_Handler(void)
{
    NVIC_SystemReset();
    for (;;)
    {
    }
}
