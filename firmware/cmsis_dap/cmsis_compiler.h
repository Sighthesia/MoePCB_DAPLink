/* cmsis_compiler.h replacement for WCH RISC-V + CMSIS-DAP.
 * The upstream cmsis_gcc.h is ARM-only (cpsie/mrs instructions) and clashes
 * with WCH core_riscv.h, so we define only the macros CMSIS-DAP uses.
 */
#ifndef __CMSIS_COMPILER_H
#define __CMSIS_COMPILER_H

#include <stdint.h>

#ifndef __ASM
#define __ASM                __asm
#endif
#ifndef __INLINE
#define __INLINE             inline
#endif
#ifndef __STATIC_INLINE
#define __STATIC_INLINE      static inline
#endif
#ifndef __STATIC_FORCEINLINE
#define __STATIC_FORCEINLINE __attribute__((always_inline)) static inline
#endif
#ifndef __WEAK
#define __WEAK               __attribute__((weak))
#endif
#ifndef __PACKED
#define __PACKED             __attribute__((packed))
#endif
#ifndef __PACKED_STRUCT
#define __PACKED_STRUCT      struct __attribute__((packed))
#endif
#ifndef __NO_RETURN
#define __NO_RETURN          __attribute__((noreturn))
#endif
#ifndef __USED
#define __USED               __attribute__((used))
#endif
#ifndef __COMPILER_BARRIER
#define __COMPILER_BARRIER() __ASM volatile("":::"memory")
#endif

/* RISC-V has no cpsid/cpsie; WCH core_riscv.h already provides
 * __enable_irq/__disable_irq via PFIC - do not redefine them here. */

#endif /* __CMSIS_COMPILER_H */
