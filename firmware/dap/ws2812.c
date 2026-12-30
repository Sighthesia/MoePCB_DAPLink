#include "ch32v20x.h"
#include "ws2812.h"

#if defined(BOARD_REIMU)
/* Two independent WS2812B-2020 chains (Netlist_ReimuMoePCB_DAPLink_2026-12-30.tel):
 *   left  (5 LEDs): U2.36/PB13 -> LED22 -> LED23 -> LED24 -> LED25 -> LED3
 *   right (7 LEDs): U2.16/PA2  -> LED21 -> LED20 -> LED16 -> LED19 -> LED18 -> LED17 -> LED15
 * Logical indices 0..4 map to left; 5..11 map to right. Origin rotation stays
 * 0 until the physical perimeter order is verified on the board. */
#define WS2812_LEFT_GPIO    GPIOB
#define WS2812_LEFT_PIN     GPIO_Pin_13
#define WS2812_RIGHT_GPIO   GPIOA
#define WS2812_RIGHT_PIN    GPIO_Pin_2
#define WS2812_FIRST_INDEX  0U
#else
#define WS2812_GPIO  GPIOA
#define WS2812_PIN   GPIO_Pin_2

/* Chain order from the MCU is LED6, LED7, LED8, LED5, LED4, LED3. The first
 * device sits at the board's lower-left corner and the last at the lower-right
 * one, so the chain already runs clockwise around the board.
 *
 * The animation cycle starts at the chain's FOURTH device and walks forward:
 * 4, 5, 6, 1, 2, 3, 4, ... Rotate the origin by three so logical pixel zero
 * lands on that device, and keep the chain direction as the logical
 * direction. */
#define WS2812_FIRST_INDEX  3U
#endif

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

#if defined(__riscv)
/* The bit-banger below is a strict 800 kHz stream: one stretched high or low
 * phase corrupts every following LED in the chain, which shows up as random
 * bright pixels. USBFS and the BLE baseband both interrupt at up to millisecond
 * cadence, so the 144-bit frame (~180 us) must run without them. Mask through
 * PFIC IENR/IRER, not mstatus: writing mstatus from this send path is a known
 * hang on this board (AGENTS.md and config_store.c both record it). */
static void ws2812_irq_mask(uint32_t saved[8])
{
    uint8_t i;

    for (i = 0U; i < 8U; ++i)
    {
        saved[i] = NVIC->ISR[i];
    }
    for (i = 0U; i < 8U; ++i)
    {
        NVIC->IRER[i] = 0xFFFFFFFFU;
    }
    __asm volatile ("fence.i" ::: "memory");
}

static void ws2812_irq_restore(const uint32_t saved[8])
{
    uint8_t i;

    for (i = 0U; i < 8U; ++i)
    {
        if (saved[i] != 0U)
        {
            NVIC->IENR[i] = saved[i];
        }
    }
    __asm volatile ("fence.i" ::: "memory");
}
#else
static void ws2812_irq_mask(uint32_t saved[8])
{
    uint8_t i;

    for (i = 0U; i < 8U; ++i)
    {
        saved[i] = 0U;
    }
}

static void ws2812_irq_restore(const uint32_t saved[8])
{
    (void)saved;
}
#endif

static void ws2812_send(void)
{
    uint8_t i;
    uint32_t saved_ien[8];

    /* Interrupts stay off only for the bit stream itself. The reset/low tail
     * is allowed to be stretched by an interrupt: WS2812 only requires it to
     * be *longer* than the latch minimum. */
    ws2812_irq_mask(saved_ien);
#if defined(BOARD_REIMU)
    for (i = 0U; i < WS2812_LEFT_COUNT; ++i)
    {
        ws2812_send_byte(WS2812_LEFT_GPIO, WS2812_LEFT_PIN, pixels[i].green);
        ws2812_send_byte(WS2812_LEFT_GPIO, WS2812_LEFT_PIN, pixels[i].red);
        ws2812_send_byte(WS2812_LEFT_GPIO, WS2812_LEFT_PIN, pixels[i].blue);
    }
    WS2812_LEFT_GPIO->BCR = WS2812_LEFT_PIN;

    for (i = WS2812_LEFT_COUNT; i < WS2812_LED_COUNT; ++i)
    {
        ws2812_send_byte(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN, pixels[i].green);
        ws2812_send_byte(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN, pixels[i].red);
        ws2812_send_byte(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN, pixels[i].blue);
    }
    WS2812_RIGHT_GPIO->BCR = WS2812_RIGHT_PIN;
#else
    for (i = 0U; i < WS2812_LED_COUNT; ++i)
    {
        ws2812_send_byte(WS2812_GPIO, WS2812_PIN, pixels[i].green);
        ws2812_send_byte(WS2812_GPIO, WS2812_PIN, pixels[i].red);
        ws2812_send_byte(WS2812_GPIO, WS2812_PIN, pixels[i].blue);
    }
    WS2812_GPIO->BCR = WS2812_PIN;
#endif
    ws2812_irq_restore(saved_ien);

    for (volatile uint32_t i = 0U; i < 12000U; ++i)
    {
        __NOP();
    }
}

void WS2812_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

#if defined(BOARD_REIMU)
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB, ENABLE);

    GPIO_ResetBits(WS2812_LEFT_GPIO, WS2812_LEFT_PIN);
    gpio.GPIO_Pin = WS2812_LEFT_PIN;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(WS2812_LEFT_GPIO, &gpio);

    GPIO_ResetBits(WS2812_RIGHT_GPIO, WS2812_RIGHT_PIN);
    gpio.GPIO_Pin = WS2812_RIGHT_PIN;
    GPIO_Init(WS2812_RIGHT_GPIO, &gpio);
#else
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);
    GPIO_ResetBits(WS2812_GPIO, WS2812_PIN);
    gpio.GPIO_Pin = WS2812_PIN;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(WS2812_GPIO, &gpio);
#endif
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
