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

void MoEPCB_Broadcaster_Init(void);

__attribute__((aligned(4))) uint32_t MEM_BUF[BLE_MEMHEAP_SIZE / 4];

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
    SystemCoreClockUpdate();
    Delay_Init();
    WCHBLE_Init();
    HAL_Init();
    GAPRole_BroadcasterInit();
    at2401c_init();
    MoEPCB_Broadcaster_Init();
    for (;;)
    {
        TMOS_SystemProcess();
    }
}
