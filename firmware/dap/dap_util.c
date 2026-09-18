/* dap_util.c - minimal helpers for DAP firmware (Delay_Us used by WCH USB driver)
 * USB driver base: openwch/ch32v20x EVT
 * https://github.com/openwch/ch32v20x
 */
#include "ch32v20x.h"

/* SysTick-based microsecond delay (SysTick counts at HCLK/8) */
void Delay_Us(uint32_t n)
{
    uint64_t target;
    SysTick->CTLR = 0;
    SysTick->SR = 0;
    SysTick->CNT = 0;
    target = (uint64_t)n * (SystemCoreClock / 8000000U);
    SysTick->CMP = target;
    SysTick->CTLR = 1U;
    while((SysTick->SR & 1U) == 0U)
    {
    }
    SysTick->CTLR = 0;
}
