#include "ch32v20x.h"
#include "ws2812.h"
#include "led_animation.h"

int main(void)
{
    SystemCoreClockUpdate();
    WS2812_Init();
    LED_Animation_Init();
    while (1) {
        LED_Animation_Service();
    }
}
