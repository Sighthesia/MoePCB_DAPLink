/*
 * WCH Broadcaster example with Cirno's AT2401C front-end control.
 *
 * Upstream BLE role/application flow:
 * https://github.com/openwch/ch32v20x
 * AT2401C control truth table: TXEN=1 selects TX, RXEN=1 selects RX.
 */
#include "CONFIG.h"
#include "HAL.h"
#include "broadcaster.h"

__attribute__((aligned(4))) uint32_t MEM_BUF[BLE_MEMHEAP_SIZE / 4];

int main(void)
{
    GPIO_InitTypeDef gpio = {0};
    blePaControlConfig_t pa_control = {0};

    SystemCoreClockUpdate();
    Delay_Init();
    WCHBLE_Init();
    HAL_Init();
    GAPRole_BroadcasterInit();

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    gpio.GPIO_Pin = GPIO_Pin_11 | GPIO_Pin_12;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);

    /* TXEN=PA12 and RXEN=PA11; both low is AT2401C shutdown. */
    GPIOA->BCR = GPIO_Pin_11 | GPIO_Pin_12;
    pa_control.txEnableGPIO = (uint32_t)&GPIOA->BSHR;
    pa_control.txDisableGPIO = (uint32_t)&GPIOA->BCR;
    pa_control.tx_pin = GPIO_Pin_12;
    pa_control.rxEnableGPIO = (uint32_t)&GPIOA->BSHR;
    pa_control.rxDisableGPIO = (uint32_t)&GPIOA->BCR;
    pa_control.rx_pin = GPIO_Pin_11;
    BLE_PAControlInit(&pa_control);
    BLE_RegInit();

    Broadcaster_Init();
    for (;;)
    {
        TMOS_SystemProcess();
    }
}
