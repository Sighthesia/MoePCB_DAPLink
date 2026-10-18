/* moepcb_fault_report.c - crash/hang forensics for the BLE runtime image
 *
 * Design notes (read before changing):
 *
 * - The record lives in `.noinit`, i.e. past `_ebss` in Link_ble.ld, so the
 *   startup's BSS clear (startup_ch32v20x_D8W.S, `_sbss`..`_ebss`) does not
 *   touch it and it survives `NVIC_SystemReset()` / the IWDG reset / an NRST.
 *   A power cycle loses it, which is what makes the report self-clearing.
 *
 * - Every boot compares a build fingerprint (hash of __DATE__/__TIME__, unique
 *   per build because this Makefile compiles a whole image in one invocation).
 *   A record written by a *different* image is dropped: otherwise flashing a
 *   fixed image while an old report is still in RAM would make the new image
 *   boot straight into report mode and look like it still crashes.
 *
 * - The fault handler latches and reboots instead of spinning. WCH's own BLE
 *   examples reboot from HardFault_Handler for the same reason (a spinning
 *   handler looks exactly like a hung target on every host-side probe).
 *   Reference: openwch/ch32v20x, EVT/EXAM/BLE/<example>/APP/ch32v20x_it.c
 *   https://github.com/openwch/ch32v20x
 *
 * - The exception CSRs are read with inline asm on purpose: the SDK's
 *   __get_MCAUSE()/__get_MEPC()/__get_MTVAL() live in
 *   SRC/Core/core_riscv.c, which none of this repo's images compile (they use
 *   the peripheral drivers and the startup file only).
 */
#include "ch32v20x.h"
#include "ch32v20x_iwdg.h"
#include "moepcb_fault_report.h"

/* "BLE D" in little endian - only ever written by the latches below. */
#define MOEPCB_FAULT_MAGIC 0x424C4544UL

typedef struct {
    uint32_t magic;       /* MOEPCB_FAULT_MAGIC once a boot has claimed it  */
    uint32_t kind;        /* MOEPCB_FAULT_KIND_*                            */
    uint32_t fingerprint; /* build fingerprint of the image that wrote this */
    uint32_t mcause;      /* exception CSRs, latched by the fault handler   */
    uint32_t mepc;
    uint32_t mtval;
    uint32_t heartbeat;   /* completed main-loop iterations                 */
    uint32_t stage;       /* last BLE bring-up stage seen                   */
    uint32_t boots;       /* how many boots this record has been through    */
    uint32_t resets;      /* packed RCC reset flags seen at this boot       */
} moepcb_fault_record_t;

/* Deliberately not volatile-typed as a whole: the accesses below are either
 * single stores from a trap handler or copies under our own control, and the
 * snapshot needs to read it as plain memory. */
__attribute__((section(".noinit"), aligned(4)))
static moepcb_fault_record_t g_moepcb_fault_record;

static volatile uint32_t g_moepcb_fault_clear_request;

static uint32_t fault_fingerprint(void)
{
    /* FNV-1a over the per-build compile stamp. */
    const char *s = __DATE__ " " __TIME__;
    uint32_t h = 2166136261UL;

    while (*s != '\0')
    {
        h ^= (uint32_t)(uint8_t)(*s++);
        h *= 16777619UL;
    }
    return h;
}

static uint32_t fault_csr_mcause(void)
{
    uint32_t v;
    __asm__ volatile ("csrr %0, mcause" : "=r"(v));
    return v;
}

static uint32_t fault_csr_mepc(void)
{
    uint32_t v;
    __asm__ volatile ("csrr %0, mepc" : "=r"(v));
    return v;
}

static uint32_t fault_csr_mtval(void)
{
    uint32_t v;
    __asm__ volatile ("csrr %0, mtval" : "=r"(v));
    return v;
}

static uint32_t fault_reset_flags(void)
{
    uint32_t packed = 0U;

    if (RCC_GetFlagStatus(RCC_FLAG_PORRST) != RESET)   packed |= 1U << 0;
    if (RCC_GetFlagStatus(RCC_FLAG_PINRST) != RESET)   packed |= 1U << 1;
    if (RCC_GetFlagStatus(RCC_FLAG_SFTRST) != RESET)   packed |= 1U << 2;
    if (RCC_GetFlagStatus(RCC_FLAG_IWDGRST) != RESET)  packed |= 1U << 3;
    if (RCC_GetFlagStatus(RCC_FLAG_WWDGRST) != RESET)  packed |= 1U << 4;
    if (RCC_GetFlagStatus(RCC_FLAG_LPWRRST) != RESET)  packed |= 1U << 5;
    return packed;
}

static void fault_latch(uint32_t kind)
{
    moepcb_fault_record_t *r = &g_moepcb_fault_record;

    r->magic = MOEPCB_FAULT_MAGIC;
    r->fingerprint = fault_fingerprint();
    r->kind = kind;
    r->mcause = fault_csr_mcause();
    r->mepc = fault_csr_mepc();
    r->mtval = fault_csr_mtval();
    /* heartbeat / stage / boots are kept: they are the context of the crash. */
}

/* Reboot from the trap instead of spinning. See the file header for why.
 * `interrupt("WCH-Interrupt-fast")` matches the vendor's handlers in
 * ch32v20x_it.c: the startup enables QingKe V4 hardware stacking, so the trap
 * frame is pushed by hardware and the handler must not re-save it. */
__attribute__((interrupt("WCH-Interrupt-fast"), noinline))
void HardFault_Handler(void)
{
    fault_latch(MOEPCB_FAULT_KIND_HARDFAULT);
    NVIC_SystemReset();
    for (;;)
    {
    }
}

__attribute__((interrupt("WCH-Interrupt-fast"), noinline))
void NMI_Handler(void)
{
    fault_latch(MOEPCB_FAULT_KIND_NMI);
    NVIC_SystemReset();
    for (;;)
    {
    }
}

int MoEPCB_FaultReportInit(void)
{
    moepcb_fault_record_t *r = &g_moepcb_fault_record;
    uint32_t flags = fault_reset_flags();
    uint32_t fingerprint = fault_fingerprint();
    int pending;

    if ((r->magic != MOEPCB_FAULT_MAGIC) || (r->fingerprint != fingerprint))
    {
        /* Cold boot, or a report left by a different build: start clean. */
        r->magic = MOEPCB_FAULT_MAGIC;
        r->fingerprint = fingerprint;
        r->kind = MOEPCB_FAULT_KIND_NONE;
        r->mcause = 0U;
        r->mepc = 0U;
        r->mtval = 0U;
        r->heartbeat = 0U;
        r->stage = 0U;
        r->boots = 1U;
    }
    else
    {
        r->boots++;
    }

    /* A watchdog reset means the previous boot's main loop stopped without
     * raising an exception - the record has no kind of its own. */
    if ((r->kind == MOEPCB_FAULT_KIND_NONE) && ((flags & (1U << 3)) != 0U))
    {
        r->kind = MOEPCB_FAULT_KIND_WATCHDOG;
    }

    r->resets = flags;
    g_moepcb_fault_clear_request = 0U;

    /* Only meaningful for the boot we are in; clear so the next one reads its
     * own cause rather than a stale one. */
    RCC_ClearFlag();

    /* Nothing is cleared here: the record stays readable until a power cycle
     * or an explicit host clear (vendor sub-command 0x14), so the report can
     * be read as many times as needed. */
    pending = (r->kind != MOEPCB_FAULT_KIND_NONE) ? 1 : 0;
    return pending;
}

void MoEPCB_FaultReportNoteStage(uint8_t stage)
{
    g_moepcb_fault_record.stage = (uint32_t)stage;
}

void MoEPCB_FaultReportHeartbeat(void)
{
    g_moepcb_fault_record.heartbeat++;
}

void MoEPCB_FaultReportArmWatchdog(void)
{
    /* The IWDG is clocked from the LSI. ble_time_init() enables it too, but
     * this runs earlier (before the BLE bring-up we are guarding), so bring it
     * up here: no other path may depend on the RTC clock being configured. */
    RCC_LSICmd(ENABLE);
    {
        /* Timeout only has to be longer than any legitimate loop iteration;
         * ~4 s at 40 kHz. The counter is bounded so a dead LSI cannot wedge
         * the boot here. */
        uint32_t guard = 1000000U;
        while ((RCC_GetFlagStatus(RCC_FLAG_LSIRDY) == RESET) && (guard != 0U))
        {
            guard--;
        }
    }

    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
    IWDG_SetPrescaler(IWDG_Prescaler_64);
    IWDG_SetReload(2500U); /* 2500 * 64 / 40 kHz = 4.0 s */
    IWDG_ReloadCounter();
    IWDG_Enable();
}

void MoEPCB_FaultReportFeedWatchdog(void)
{
    IWDG_ReloadCounter();
}

uint32_t MoEPCB_FaultReportSnapshot(uint8_t *out)
{
    const moepcb_fault_record_t *r = &g_moepcb_fault_record;
    uint32_t words[MOEPCB_FAULT_PAYLOAD_LEN / 4U];
    uint32_t i;

    words[0] = r->magic;
    words[1] = r->kind;
    words[2] = r->fingerprint;
    words[3] = r->mcause;
    words[4] = r->mepc;
    words[5] = r->mtval;
    words[6] = r->heartbeat;
    words[7] = r->stage;
    words[8] = r->boots;
    words[9] = r->resets;

    for (i = 0U; i < (MOEPCB_FAULT_PAYLOAD_LEN / 4U); ++i)
    {
        out[i * 4U + 0U] = (uint8_t)(words[i] & 0xFFU);
        out[i * 4U + 1U] = (uint8_t)((words[i] >> 8) & 0xFFU);
        out[i * 4U + 2U] = (uint8_t)((words[i] >> 16) & 0xFFU);
        out[i * 4U + 3U] = (uint8_t)((words[i] >> 24) & 0xFFU);
    }
    return MOEPCB_FAULT_PAYLOAD_LEN;
}

void MoEPCB_FaultReportRequestClear(void)
{
    g_moepcb_fault_clear_request = 1U;
}

int MoEPCB_FaultReportClearPending(void)
{
    if (g_moepcb_fault_clear_request == 0U)
    {
        return 0;
    }

    /* Consume the request and drop the record *here*, before the caller
     * reboots: `kind` (and the magic) are exactly what decides report mode on
     * the next boot, so a clear that only set a flag and reset would come back
     * up in report mode again and never return to the BLE path. */
    g_moepcb_fault_record.magic = 0U;
    g_moepcb_fault_record.kind = MOEPCB_FAULT_KIND_NONE;
    g_moepcb_fault_record.mcause = 0U;
    g_moepcb_fault_record.mepc = 0U;
    g_moepcb_fault_record.mtval = 0U;
    g_moepcb_fault_clear_request = 0U;
    return 1;
}
