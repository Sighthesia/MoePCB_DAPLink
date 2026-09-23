#include "ch32v20x.h"
#include "ws2812.h"

#define WS2812_LEFT_GPIO  GPIOB
#define WS2812_LEFT_PIN   GPIO_Pin_13
#define WS2812_RIGHT_GPIO GPIOA
#define WS2812_RIGHT_PIN  GPIO_Pin_2

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} WS2812_Color;

static WS2812_Color left_pixels[WS2812_LEFT_COUNT];
static WS2812_Color right_pixels[WS2812_RIGHT_COUNT];

static void ws2812_send_byte(GPIO_TypeDef *gpio, uint16_t pin, uint8_t value)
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
        : [gpio] "r" (gpio), [pin] "r" ((uint32_t)pin),
          [value] "r" ((uint32_t)value)
        : "t0", "t1", "memory");
}

static void ws2812_send(GPIO_TypeDef *gpio, uint16_t pin,
                        const WS2812_Color *pixels, uint8_t count)
{
    uint32_t interrupt_state;

    __asm__ volatile ("csrr %0, mstatus" : "=r" (interrupt_state) : : "memory");
    __asm__ volatile ("csrci mstatus, 8" : : : "memory");
    for (uint8_t i = 0U; i < count; ++i) {
        ws2812_send_byte(gpio, pin, pixels[i].green);
        ws2812_send_byte(gpio, pin, pixels[i].red);
        ws2812_send_byte(gpio, pin, pixels[i].blue);
    }

    gpio->BCR = pin;
    for (volatile uint32_t i = 0U; i < 12000U; ++i) {
        __NOP();
    }
    if ((interrupt_state & 8U) != 0U) {
        __asm__ volatile ("csrsi mstatus, 8" : : : "memory");
    }
}

void WS2812_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB,
                           ENABLE);

    GPIO_ResetBits(WS2812_LEFT_GPIO, WS2812_LEFT_PIN);
    GPIO_ResetBits(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN);
    gpio.GPIO_Pin = WS2812_LEFT_PIN;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(WS2812_LEFT_GPIO, &gpio);
    gpio.GPIO_Pin = WS2812_RIGHT_PIN;
    GPIO_Init(WS2812_RIGHT_GPIO, &gpio);

}

void WS2812_SetPixel(WS2812_Strip strip, uint8_t index,
                     uint8_t red, uint8_t green, uint8_t blue)
{
    WS2812_Color *pixels;
    uint8_t count;

    if (strip == WS2812_STRIP_LEFT) {
        pixels = left_pixels;
        count = WS2812_LEFT_COUNT;
    } else if (strip == WS2812_STRIP_RIGHT) {
        pixels = right_pixels;
        count = WS2812_RIGHT_COUNT;
    } else {
        return;
    }

    if (index < count) {
        pixels[index].red = red;
        pixels[index].green = green;
        pixels[index].blue = blue;
    }
}

void WS2812_Clear(WS2812_Strip strip)
{
    WS2812_Color *pixels;
    uint8_t count;

    if (strip == WS2812_STRIP_LEFT) {
        pixels = left_pixels;
        count = WS2812_LEFT_COUNT;
    } else if (strip == WS2812_STRIP_RIGHT) {
        pixels = right_pixels;
        count = WS2812_RIGHT_COUNT;
    } else {
        return;
    }

    for (uint8_t i = 0U; i < count; ++i) {
        pixels[i].red = 0U;
        pixels[i].green = 0U;
        pixels[i].blue = 0U;
    }
}

void WS2812_Show(WS2812_Strip strip)
{
    if (strip == WS2812_STRIP_LEFT) {
        ws2812_send(WS2812_LEFT_GPIO, WS2812_LEFT_PIN,
                    left_pixels, WS2812_LEFT_COUNT);
    } else if (strip == WS2812_STRIP_RIGHT) {
        ws2812_send(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN,
                    right_pixels, WS2812_RIGHT_COUNT);
    }
}

void WS2812_ShowAll(void)
{
    WS2812_Show(WS2812_STRIP_LEFT);
    WS2812_Show(WS2812_STRIP_RIGHT);
}
