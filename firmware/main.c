#include "ch32v20x.h"

static void Delay250Ms(void)
{
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    SysTick->CMP = SystemCoreClock / 32U - 1U;
    SysTick->CTLR = 1U;
    while((SysTick->SR & 1U) == 0U)
    {
    }
    SysTick->CTLR = 0;
}

int main(void)
{
    GPIO_InitTypeDef gpio = {0};

    SystemCoreClockUpdate();
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_ResetBits(GPIOA, GPIO_Pin_0);
    gpio.GPIO_Pin = GPIO_Pin_0;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);

    while(1)
    {
        GPIO_SetBits(GPIOA, GPIO_Pin_0);
        Delay250Ms();
        GPIO_ResetBits(GPIOA, GPIO_Pin_0);
        Delay250Ms();
    }
}
