/* usb_dap_native_runtime_main.c - ReimuMoePCB CMSIS-DAP runtime entry
 *
 * Reuses the exact native CompatibilityHID USBFS driver, descriptors, endpoint
 * buffers and interrupt handler from the enumeration-verified probe image
 * (firmware/dap/usb_hid_probe_device.c, usb_hid_probe_desc.c), and replaces
 * only the HID application layer with the DAP request/response adapter.
 * USB driver base: openwch/ch32v20x
 * https://github.com/openwch/ch32v20x
 * CMSIS-DAP core: ARM-software/CMSIS_5 (Apache-2.0)
 * https://github.com/ARM-software/CMSIS_5
 */
#include "ch32v20x.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "usb_dap_native_runtime.h"
#include "DAP_config.h"
#include "DAP.h"

#if defined(REIMU_RT_PAD_FLASH)
/* Bisection debug-e: grow flash usage past 8 KiB with inert padding while
 * keeping the RAM layout byte-identical to debug-a. NOTE: the pad must NOT
 * be volatile itself (GCC would move a volatile const into .data/RAM);
 * instead a volatile pointer holds the reference so --gc-sections keeps it.
 * RAM impact is one 4-byte pointer. */
static const uint8_t reimu_rt_pad_flash[3600] __attribute__((aligned(4))) = { 0xA5U };
static const uint8_t *volatile reimu_rt_pad_flash_keep = reimu_rt_pad_flash;
#endif

#if defined(REIMU_RT_PAD_RAM)
/* Bisection debug-f: shift the RAM layout upward (endpoint buffers move)
 * while keeping flash usage close to debug-a. main.c links first, so this
 * precedes every endpoint buffer. */
static uint8_t volatile reimu_rt_pad_ram[512] __attribute__((aligned(4)));
#endif

/* Buffers required by the reused probe driver (usb_hid_probe_class.h). */
__attribute__ ((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

int main(void)
{
    uint8_t dap_started = 0;

    SystemCoreClockUpdate();
    USBFS_RCC_Init();
    USBFS_Device_Init(ENABLE);

    while (1)
    {
#if defined(REIMU_RT_NO_DAP)
        /* Bisection debug-a: strong ISR hooks + runtime BSS stay linked, but
         * neither DAP_Setup() nor the runtime service ever runs. */
        (void)dap_started;
#if defined(REIMU_RT_PAD_FLASH)
        (void)reimu_rt_pad_flash_keep;
#endif
#if defined(REIMU_RT_PAD_RAM)
        (void)reimu_rt_pad_ram[0];
#endif
#if defined(REIMU_RT_LINK_CORE)
        /* Bisection debug-d: additionally keep the whole CMSIS-DAP core linked
         * (same retention as debug-c) without ever executing it. A volatile
         * used pointer is required: a plain (void) reference is folded away
         * by the optimizer and the core would still be garbage-collected. */
        static uint32_t (*volatile reimu_rt_keep_dap)(const uint8_t *,
                                                      uint8_t *) = &DAP_ExecuteCommand;
        (void)reimu_rt_keep_dap;
#endif
#else
        /* Configure the SWD pins only after the host has configured the device,
         * keeping the verified USB enumeration timing untouched. */
        if (!dap_started && USBFS_DevEnumStatus)
        {
#if !defined(REIMU_RT_SERVICE_ONLY)
            DAP_Setup();
#endif
            dap_started = 1;
        }

        /* Keep the native USB state machine alone until SET_CONFIGURATION has
         * completed. Runtime endpoint traffic starts only after DAP setup. */
        if (dap_started)
        {
#if !defined(REIMU_RT_SETUP_ONLY)
            DAP_Native_Runtime_Service();
#endif
        }
#endif
    }
}
