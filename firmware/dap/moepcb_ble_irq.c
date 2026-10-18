/*
 * BLE interrupt bridge for the CH32V208 D8W runtime.
 *
 * Reference: WCH's BLE_UART example, ch32v20x_it.c, from
 * https://github.com/openwch/ch32v20x
 *
 *   void BB_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
 *   void BB_IRQHandler(void) { BB_IRQLibHandler(); }
 *
 * The startup vector provides a weak BB_IRQHandler that spins forever. BLE
 * targets must provide the strong bridge below so radio events reach the WCH
 * stack. This file is included only by BLE targets.
 *
 * Why the bridge is hand-written asm
 * ---------------------------------
 * The source above is the vendor's, and it only works with WCH's own GCC: the
 * toolchain used here (PlatformIO riscv32-esp-elf-gcc 8.4) does not implement
 * the interrupt attribute and silently ignores it
 * ("warning: 'interrupt' attribute directive ignored"). Written as ordinary C
 * the bridge is therefore a bare tail call: the compiler emits `j
 * BB_IRQLibHandler` with no register save and, because the callee is an
 * ordinary C function, no `mret`.
 *
 * That is fatal rather than merely untidy. The QingKe V4 hardware prologue has
 * already pushed the trap frame when the vector is entered, and `mstatus.MIE`
 * is cleared. `BB_IRQLibHandler()` ends in `ret`, i.e. it returns to the
 * interrupted code's own `ra` - so on every baseband interrupt the interrupted
 * call chain is abandoned mid-frame with `sp` permanently shifted by the trap
 * frame, the frame is never popped, interrupts stay disabled, and the
 * caller-saved registers of the preempted code are left holding the library's
 * values. Advertising start is when the baseband first fires, so the board
 * dies within a few main-loop passes of `GAPROLE_STARTED`; the failure then
 * surfaces as an illegal instruction whose PC is whatever the shifted `ret`
 * happened to read. This is the recurring "bring-up stops the board dead,
 * LED strip frozen on its first frame" signature.
 *
 * So mirror the pattern the library itself uses for LLE_IRQHandler (and that
 * this repo already uses for USBFS_IRQHandler): save every GPR the preempted
 * code owns, `call` the library handler, restore, `mret`. `naked` keeps GCC
 * from adding a prologue/epilogue of its own.
 */
/* Declared locally (rather than via wchble.h) so the same file can be
 * compiled into both the project images and the vendor-source compat image,
 * which shadow the library header. Prototype matches wchble.h. */
extern void BB_IRQLibHandler(void);

void BB_IRQHandler(void) __attribute__((naked));

void BB_IRQHandler(void)
{
    __asm volatile(
        "addi sp, sp, -128\n"
        "sw x1,   0(sp)\n"
        "sw x3,   4(sp)\n"
        "sw x4,   8(sp)\n"
        "sw x5,  12(sp)\n"
        "sw x6,  16(sp)\n"
        "sw x7,  20(sp)\n"
        "sw x8,  24(sp)\n"
        "sw x9,  28(sp)\n"
        "sw x10, 32(sp)\n"
        "sw x11, 36(sp)\n"
        "sw x12, 40(sp)\n"
        "sw x13, 44(sp)\n"
        "sw x14, 48(sp)\n"
        "sw x15, 52(sp)\n"
        "sw x16, 56(sp)\n"
        "sw x17, 60(sp)\n"
        "sw x18, 64(sp)\n"
        "sw x19, 68(sp)\n"
        "sw x20, 72(sp)\n"
        "sw x21, 76(sp)\n"
        "sw x22, 80(sp)\n"
        "sw x23, 84(sp)\n"
        "sw x24, 88(sp)\n"
        "sw x25, 92(sp)\n"
        "sw x26, 96(sp)\n"
        "sw x27,100(sp)\n"
        "sw x28,104(sp)\n"
        "sw x29,108(sp)\n"
        "sw x30,112(sp)\n"
        "sw x31,116(sp)\n"
        "call BB_IRQLibHandler\n"
        "lw x1,   0(sp)\n"
        "lw x3,   4(sp)\n"
        "lw x4,   8(sp)\n"
        "lw x5,  12(sp)\n"
        "lw x6,  16(sp)\n"
        "lw x7,  20(sp)\n"
        "lw x8,  24(sp)\n"
        "lw x9,  28(sp)\n"
        "lw x10, 32(sp)\n"
        "lw x11, 36(sp)\n"
        "lw x12, 40(sp)\n"
        "lw x13, 44(sp)\n"
        "lw x14, 48(sp)\n"
        "lw x15, 52(sp)\n"
        "lw x16, 56(sp)\n"
        "lw x17, 60(sp)\n"
        "lw x18, 64(sp)\n"
        "lw x19, 68(sp)\n"
        "lw x20, 72(sp)\n"
        "lw x21, 76(sp)\n"
        "lw x22, 80(sp)\n"
        "lw x23, 84(sp)\n"
        "lw x24, 88(sp)\n"
        "lw x25, 92(sp)\n"
        "lw x26, 96(sp)\n"
        "lw x27,100(sp)\n"
        "lw x28,104(sp)\n"
        "lw x29,108(sp)\n"
        "lw x30,112(sp)\n"
        "lw x31,116(sp)\n"
        "addi sp, sp, 128\n"
        "mret\n");
}
