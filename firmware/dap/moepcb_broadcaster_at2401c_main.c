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
#include "moepcb_ble_profile.h"

__attribute__((aligned(4))) uint32_t MEM_BUF[BLE_MEMHEAP_SIZE / 4];

static tmosTaskID g_task_id = INVALID_TASK_ID;
static uint8_t g_adv_data[MOEPCB_BLE_ADV_MAX_BYTES];
static uint8_t g_scan_rsp_data[MOEPCB_BLE_ADV_MAX_BYTES];
static char g_device_name[MOEPCB_BLE_DEVICE_NAME_LEN];
static uint8_t g_att_device_name[MOEPCB_BLE_DEVICE_NAME_LEN];
static uint8_t g_mac[6];

static gapRolesBroadcasterCBs_t g_broadcaster_callbacks = {NULL, NULL};

static uint16_t broadcaster_task(uint8_t task_id, uint16_t events)
{
    (void)task_id;
    if ((events & 0x0001U) != 0U)
    {
        (void)GAPRole_BroadcasterStartDevice(&g_broadcaster_callbacks);
        events ^= 0x0001U;
    }
    return events;
}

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
    GAPRole_BroadcasterSetCB(&g_broadcaster_callbacks);
    at2401c_init();

    (void)MoEPCB_BleProfileDeviceName(g_mac, sizeof(g_mac), g_device_name,
                                      sizeof(g_device_name));
    for (uint8_t index = 0U; index < (uint8_t)sizeof(g_att_device_name); index++)
    {
        g_att_device_name[index] = (uint8_t)g_device_name[index];
    }
    (void)MoEPCB_BleProfileBuildAdvData(g_adv_data, sizeof(g_adv_data),
                                        &adv_len);
    (void)MoEPCB_BleProfileBuildScanRespData(g_device_name, g_scan_rsp_data,
                                             sizeof(g_scan_rsp_data),
                                             &scan_rsp_len);

    GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(advertising),
                         &advertising);
    GAPRole_SetParameter(GAPROLE_ADV_EVENT_TYPE, sizeof(uint8_t),
                         &(uint8_t){GAP_ADTYPE_ADV_NONCONN_IND});
    GAPRole_SetParameter(GAPROLE_ADVERT_DATA, adv_len, g_adv_data);
    GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, scan_rsp_len, g_scan_rsp_data);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, adv_interval);
    GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, adv_interval);

    g_task_id = TMOS_ProcessEventRegister(broadcaster_task);
    if (g_task_id != INVALID_TASK_ID)
    {
        (void)tmos_set_event(g_task_id, 0x0001U);
    }
    for (;;)
    {
        TMOS_SystemProcess();
    }
}
