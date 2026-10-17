/*
 * MoEPCB advertising-only diagnostic with Cirno's AT2401C control.
 *
 * This deliberately uses the WCH Broadcaster role and does not register GATT
 * attributes. It isolates advertising/PA behavior from the MoEPCB Peripheral
 * service registration path.
 *
 * WCH BLE role flow reference:
 * https://github.com/openwch/ch32v20x
 */
#include "CONFIG.h"
#include "HAL.h"
#include "broadcaster.h"
#include "moepcb_ble_profile.h"

__attribute__((aligned(4))) uint32_t MEM_BUF[BLE_MEMHEAP_SIZE / 4];

static uint8_t g_adv_data[MOEPCB_BLE_ADV_MAX_BYTES];
static uint8_t g_scan_rsp_data[MOEPCB_BLE_ADV_MAX_BYTES];
static char g_device_name[MOEPCB_BLE_DEVICE_NAME_LEN];
static uint8_t g_mac[6];

static void at2401c_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    blePaControlConfig_t pa_control = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    gpio.GPIO_Pin = GPIO_Pin_11 | GPIO_Pin_12;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);
    GPIOA->BCR = GPIO_Pin_11 | GPIO_Pin_12;

    pa_control.txEnableGPIO = (uint32_t)&GPIOA->BSHR;
    pa_control.txDisableGPIO = (uint32_t)&GPIOA->BCR;
    pa_control.tx_pin = GPIO_Pin_12;
    pa_control.rxEnableGPIO = (uint32_t)&GPIOA->BSHR;
    pa_control.rxDisableGPIO = (uint32_t)&GPIOA->BCR;
    pa_control.rx_pin = GPIO_Pin_11;
    BLE_PAControlInit(&pa_control);
    BLE_RegInit();
}

int main(void)
{
    uint8_t advertising = TRUE;
    uint8_t adv_len = 0U;
    uint8_t scan_rsp_len = 0U;
    uint16_t adv_interval = 160U;

    SystemCoreClockUpdate();
    Delay_Init();
    FLASH_GetMACAddress(g_mac);
    WCHBLE_Init();
    HAL_Init();
    GAPRole_BroadcasterInit();
    at2401c_init();
    /* Use the exact WCH Broadcaster task/start path used by the known-good
     * abc image. The custom payload is applied after it initializes defaults. */
    Broadcaster_Init();

    (void)MoEPCB_BleProfileDeviceName(g_mac, sizeof(g_mac), g_device_name,
                                      sizeof(g_device_name));
    (void)MoEPCB_BleProfileBuildAdvData(g_adv_data, sizeof(g_adv_data),
                                        &adv_len);
    (void)MoEPCB_BleProfileBuildScanRespData(g_device_name, g_scan_rsp_data,
                                             sizeof(g_scan_rsp_data),
                                             &scan_rsp_len);

    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(advertising),
                         &advertising);
    GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, sizeof(uint8_t),
                         &(uint8_t){GAP_ADTYPE_ADV_SCAN_IND});
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, adv_len, g_adv_data);
    GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, scan_rsp_len, g_scan_rsp_data);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, adv_interval);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, adv_interval);
    for (;;)
    {
        TMOS_SystemProcess();
    }
}
