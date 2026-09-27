#include "ch32v20x.h"
#include "ws2812.h"

#define WS2812_GPIO  GPIOA
#define WS2812_PIN   GPIO_Pin_2

/* Chain order from the MCU is LED6, LED7, LED8, LED5, LED4, LED3. The first
 * device sits at the board's lower-left corner and the last at the lower-right
 * one, so the chain already runs clockwise around the board.
 *
 * The animation cycle must start at the chain's THIRD device (the upper-left
 * LED) and walk forward: 3, 4, 5, 6, 1, 2, 3, ... Rotate the origin by two so
 * logical pixel zero lands on that device, and keep the chain direction as the
 * logical direction. */
#define WS2812_FIRST_INDEX  2U

static uint8_t ws2812_physical_index(uint8_t logical_index)
{
    return (uint8_t)((logical_index + WS2812_FIRST_INDEX) %
                     WS2812_LED_COUNT);
}

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} WS2812_Color;

static WS2812_Color pixels[WS2812_LED_COUNT];

static void ws2812_send_byte(uint8_t value)
{
    __asm__ volatile (
        "li t0, 128\n"
        "1%=: sw %[pin], 16(%[gpio])\n"
        "and t1, %[value], t0\n"
        "beqz t1, 2%=f\n"
        ".rept 58\n"
        "nop\n"
        ".endr\n"
        "sw %[pin], 20(%[gpio])\n"
        ".rept 53\n"
        "nop\n"
        ".endr\n"
        "j 3%=f\n"
        "2%=: .rept 29\n"
        "nop\n"
        ".endr\n"
        "sw %[pin], 20(%[gpio])\n"
        ".rept 83\n"
        "nop\n"
        ".endr\n"
        "3%=: srli t0, t0, 1\n"
        "bnez t0, 1%=b\n"
        :
        : [gpio] "r" (WS2812_GPIO), [pin] "r" ((uint32_t)WS2812_PIN),
          [value] "r" ((uint32_t)value)
        : "t0", "t1", "memory");
}

static void ws2812_send(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        ws2812_send_byte(pixels[i].green);
        ws2812_send_byte(pixels[i].red);
        ws2812_send_byte(pixels[i].blue);
    }

    WS2812_GPIO->BCR = WS2812_PIN;
    for (volatile uint32_t i = 0U; i < 12000U; ++i)
    {
        __NOP();
    }
}

void WS2812_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_ResetBits(WS2812_GPIO, WS2812_PIN);
    gpio.GPIO_Pin = WS2812_PIN;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(WS2812_GPIO, &gpio);
}

void WS2812_SetPixel(uint8_t logical_index, uint8_t red, uint8_t green,
                     uint8_t blue)
{
    uint8_t index;

    if (logical_index >= WS2812_LED_COUNT)
    {
        return;
    }

    index = ws2812_physical_index(logical_index);
    pixels[index].red = red;
    pixels[index].green = green;
    pixels[index].blue = blue;
}

void WS2812_SetPhysicalPixel(uint8_t index, uint8_t red, uint8_t green,
                             uint8_t blue)
{
    if (index < WS2812_LED_COUNT)
    {
        pixels[index].red = red;
        pixels[index].green = green;
        pixels[index].blue = blue;
    }
}

void WS2812_Clear(void)
{
    uint8_t i;

    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        pixels[i].red = 0U;
        pixels[i].green = 0U;
        pixels[i].blue = 0U;
    }
}

void WS2812_Show(void)
{
    ws2812_send();
}
