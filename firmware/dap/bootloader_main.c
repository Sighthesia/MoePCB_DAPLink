/* bootloader_main.c - 16 KiB MoePCB Bootloader (CH32V208WBU6)
 *
 * Boot flow on reset:
 *   1. Read & clear the 16-byte RAM mailbox at 0x2000FFF0 (detects software
 *      "reboot to DFU" request from the application).
 *   2. Run MoEPCB_BootDecide():
 *      - If OTA metadata (0x08076000) is PENDING and Slot B (0x0803C000) passes
 *        CRC-32 + board_id checks, copy Slot B -> Slot A (0x08004000), verify
 *        Slot A CRC-32, mark CONFIRMED, and NVIC_SystemReset() so the new app
 *        starts from a completely clean hardware state.
 *      - If no DFU request and Slot A looks valid, jump straight to 0x00004000
 *        without initializing USB or enabling any interrupts.
 *   3. Otherwise (DFU requested or Slot A blank/corrupt), bring up USBFS HID
 *      (VID 0x1A86, PID 0x8019, Usage Page 0xFF00, product "Cirno DAPLink
 *      Bootloader" / "Reimu DAPLink Bootloader") and serve WebHID OTA commands
 *      writing directly into
 *      Slot A.
 */

#include <stdint.h>
#include <stddef.h>

#include "ch32v20x.h"
#include "debug.h"
#include "usb_hid_probe_device.h"
#include "usb_hid_probe_class.h"
#include "moepcb_boot_meta.h"
#include "moepcb_boot_core.h"
#include "moepcb_ota.h"
#include "moepcb_device_id.h"
#include "fw_version.h"

/* Buffers required by usb_hid_probe_device.c */
__attribute__((aligned(4))) uint8_t HID_Report_Buffer[64];
volatile uint8_t HID_Set_Report_Flag = SET_REPORT_DEAL_OVER;

/* Declared in usb_hid_probe_device.c */
extern uint8_t USBFS_Endp_DataUp(uint8_t endp, uint8_t *pbuf, uint16_t len, uint8_t mod);

/* Single-slot HID request/response staging between USBFS ISR and main loop. */
static volatile uint8_t g_rx_ready = 0U;
static uint8_t g_rx_buf[64];
static uint16_t g_rx_len = 0U;
static uint8_t g_tx_buf[64];

static void boot_spin_delay(volatile uint32_t loops)
{
    while (loops-- > 0U)
    {
        __asm volatile ("nop");
    }
}

/* NOTE (2026-12-31 bring-up): Delay_Init() must stay AFTER USBFS_Device_Init(),
 * mirroring the runtime image. Calling it before made USBFS_Device_Init()'s
 * Delay_Us(10) never return on hardware (p_us != 0 path), so the device never
 * enumerated; with p_us == 0 (runtime order) it returns immediately. Mechanism
 * unproven -- flagged as Hypothesis in .specs/2026-12-31-cirno-bootloader-bringup.md. */

/* Called from USBFS_IRQHandler_C when an EP1 OUT HID report arrives. */
uint8_t USB_HID_Probe_OnEp1Out(const uint8_t *buf, uint16_t len)
{
    uint16_t i;
    if (g_rx_ready != 0U)
    {
        return 0U;
    }
    if (len > 64U)
    {
        len = 64U;
    }
    for (i = 0U; i < len; ++i)
    {
        g_rx_buf[i] = buf[i];
    }
    g_rx_len = len;
    g_rx_ready = 1U;
    return 1U;
}

static void boot_send_hid_reply(const uint8_t *buf)
{
    while (USBFS_Endp_Busy[DEF_UEP2] != 0U)
    {
    }
    (void)USBFS_Endp_DataUp(DEF_UEP2, (uint8_t *)buf, 64U, DEF_UEP_CPY_LOAD);
}

static void boot_handle_hid_packet(const uint8_t *req, uint16_t len)
{
    uint16_t i;
    for (i = 0U; i < 64U; ++i)
    {
        g_tx_buf[i] = 0U;
    }

    if (len < 2U)
    {
        g_tx_buf[0] = 0xFFU;
        boot_send_hid_reply(g_tx_buf);
        return;
    }

    /* ID_DAP_Info (0x00, 0x04) -> firmware version string "boot-<commit>" */
    if ((req[0] == 0x00U) && (req[1] == 0x04U))
    {
        static const char ver[] = "boot-" CIRNO_FW_VERSION;
        uint8_t n = (uint8_t)(sizeof(ver) - 1U);
        if (n > 60U)
        {
            n = 60U;
        }
        g_tx_buf[0] = 0x00U;
        g_tx_buf[1] = n;
        for (i = 0U; i < n; ++i)
        {
            g_tx_buf[2U + i] = (uint8_t)ver[i];
        }
        boot_send_hid_reply(g_tx_buf);
        return;
    }

    /* Vendor commands: [0x80, subcmd, ...] */
    if (req[0] == 0x80U)
    {
        uint8_t sub = req[1];
        g_tx_buf[0] = 0x80U;

        if (sub == 0x22U) /* MOEPCB_DEVICE_ID */
        {
            g_tx_buf[1] = 0x64U;
            g_tx_buf[2] = (MoEPCB_DeviceIdRead(&g_tx_buf[3]) == 0) ? 1U : 0U;
            boot_send_hid_reply(g_tx_buf);
            return;
        }

        if (sub == 0x29U) /* Unified OTA command */
        {
            (void)MoEPCB_OtaHandle(MoEPCB_OtaGlobal(),
                                   MOEPCB_OTA_USB_MAX_CHUNK,
                                   &req[2],
                                   (uint16_t)(len - 2U),
                                   &g_tx_buf[1],
                                   63U);
            boot_send_hid_reply(g_tx_buf);
            return;
        }

        g_tx_buf[1] = 0xFFU;
        boot_send_hid_reply(g_tx_buf);
        return;
    }

    g_tx_buf[0] = 0xFFU;
    boot_send_hid_reply(g_tx_buf);
}

static void boot_jump_to_app(void)
{
    uint32_t i;
    void (*app_entry)(void) = (void (*)(void))(uintptr_t)MOEPCB_SLOT_A_EXEC_ADDR;

    /* Mask and clear every PFIC interrupt so App's startup enters cleanly. */
    for (i = 0U; i < 8U; ++i)
    {
        NVIC->IRER[i] = 0xFFFFFFFFU;
        NVIC->IPRR[i] = 0xFFFFFFFFU;
    }
    __asm volatile ("fence.i" ::);
    app_entry();
    while (1)
    {
    }
}

static void boot_usb_disconnect(void)
{
    USBFS_Device_Init(DISABLE);
    /* Pull D+ low (PD_DIS=0 enables pulldown) so host detects clean detach. */
    USBFSD->UDEV_CTRL = USBFS_UD_PORT_EN;
    boot_spin_delay(300000U);
}

int main(void)
{
    moepcb_boot_mailbox_t *mb = (moepcb_boot_mailbox_t *)MOEPCB_BOOT_MAILBOX_ADDR;
    uint8_t force_dfu = 0U;
    moepcb_boot_decision_t decision;

    SystemCoreClockUpdate();

    if ((mb->magic == MOEPCB_BOOT_MAILBOX_DFU) &&
        (mb->magic_inv == MOEPCB_BOOT_MAILBOX_DFU_INV))
    {
        force_dfu = 1U;
    }
    /* Always clear the mailbox immediately so a crash/reset never loops in DFU. */
    mb->magic     = 0U;
    mb->magic_inv = 0U;

    decision = MoEPCB_BootDecide(MoEPCB_BootDefaultFlashOps(),
                                 force_dfu,
                                 MOEPCB_THIS_BOARD_ID,
                                 NULL);

    if (decision == MOEPCB_BOOT_REBOOT_TO_APP)
    {
        NVIC_SystemReset();
        while (1)
        {
        }
    }

    if (decision == MOEPCB_BOOT_JUMP_APP)
    {
        boot_jump_to_app();
    }

    /* Enter USB HID DFU recovery mode (writes directly to Slot A). */
    MoEPCB_OtaGlobalInit(MOEPCB_OTA_MODE_BOOTLOADER);

    USBFS_RCC_Init();
    MoEPCB_UsbSerialNumberInit();
    USBFS_Device_Init(ENABLE);
    Delay_Init();

    while (1)
    {
        if (g_rx_ready != 0U)
        {
            uint16_t len = g_rx_len;
            boot_handle_hid_packet(g_rx_buf, len);
            g_rx_ready = 0U;
        }

        if (MoEPCB_OtaRebootPending(MoEPCB_OtaGlobal()) != 0U)
        {
            uint8_t to_dfu = (MoEPCB_OtaRebootPending(MoEPCB_OtaGlobal()) == 2U) ? 1U : 0U;
            /* Let the final USB IN status report finish before detaching D+. */
            while (USBFS_Endp_Busy[DEF_UEP2] != 0U)
            {
            }
            boot_spin_delay(400000U);
            boot_usb_disconnect();
            MoEPCB_BootExecuteReboot(to_dfu);
        }
    }
}
