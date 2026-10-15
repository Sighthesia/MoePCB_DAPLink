/*
 * GPIO-only probe image for Cirno's AT2401C control wiring.
 *
 * This image deliberately does not initialize USB or the BLE stack. PA11 and
 * PA12 are driven with different, stable square waves so the C3/C4 scope
 * channels can be checked independently of BLE scheduling and RF activity.
 */
#include "ch32v20x.h"
#include "ch32v20x_gpio.h"
#include "ch32v20x_rcc.h"
#include "debug.h"

#define PA11_PIN GPIO_Pin_11
#define PA12_PIN GPIO_Pin_12
#define TOGGLE_TICK_US 100U
#define PA11_HALF_PERIOD_TICKS 5U
#define PA12_HALF_PERIOD_TICKS 10U

int main(void)
{
    GPIO_InitTypeDef gpio = {0};
    uint8_t pa11_high = 0U;
    uint8_t pa12_high = 0U;
    uint8_t pa11_ticks = 0U;
    uint8_t pa12_ticks = 0U;

    SystemCoreClockUpdate();
    Delay_Init();

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    gpio.GPIO_Pin = PA11_PIN | PA12_PIN;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOA, &gpio);
    GPIOA->BCR = PA11_PIN | PA12_PIN;

    for (;;)
    {
        Delay_Us(TOGGLE_TICK_US);

        ++pa11_ticks;
        if (pa11_ticks >= PA11_HALF_PERIOD_TICKS)
        {
            pa11_ticks = 0U;
            pa11_high ^= 1U;
            if (pa11_high != 0U)
            {
                GPIOA->BSHR = PA11_PIN;
            }
            else
            {
                GPIOA->BCR = PA11_PIN;
            }
        }

        ++pa12_ticks;
        if (pa12_ticks >= PA12_HALF_PERIOD_TICKS)
        {
            pa12_ticks = 0U;
            pa12_high ^= 1U;
            if (pa12_high != 0U)
            {
                GPIOA->BSHR = PA12_PIN;
            }
            else
            {
                GPIOA->BCR = PA12_PIN;
            }
        }
    }
}
