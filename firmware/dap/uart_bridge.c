/* uart_bridge.c - USART1 <-> CDC-ACM byte bridge */
#ifdef REIMU_CDC_VCP

#include "ch32v20x.h"
#include "usb_cdc_acm.h"
#include "uart_bridge.h"
#include "uart_dma.h"
#include <string.h>

#define BARRIER()          __asm volatile ("" ::: "memory")
#define BRIDGE_RING_SIZE   512U
#define BRIDGE_RING_MASK   (BRIDGE_RING_SIZE - 1U)
#define BRIDGE_CHUNK       64U

/* Both rings are owned by the main loop. DMA owns its separate circular RX
 * buffer, and uart_dma_to_rx_ring() is the only bridge-side reader of it. */
static uint8_t rx_ring[BRIDGE_RING_SIZE];
static uint16_t rx_head;
static uint16_t rx_tail;
static uint8_t tx_ring[BRIDGE_RING_SIZE];
static uint16_t tx_head;
static uint16_t tx_tail;

static uint32_t rx_overrun;
static uint32_t tx_starved;

static CDC_LINE_CODING active_coding = {
    115200UL, 0U, 0U, 8U
};
static uint32_t applied_coding_generation;

#if defined(BOARD_REIMU)
#define BRIDGE_UART          USART3
#define BRIDGE_UART_GPIO     GPIOB
#define BRIDGE_UART_TX_PIN   GPIO_Pin_10
#define BRIDGE_UART_RX_PIN   GPIO_Pin_11
#define BRIDGE_GPIO_CLK      RCC_APB2Periph_GPIOB
#else
#define BRIDGE_UART          USART1
#define BRIDGE_UART_GPIO     GPIOA
#define BRIDGE_UART_TX_PIN   GPIO_Pin_9
#define BRIDGE_UART_RX_PIN   GPIO_Pin_10
#define BRIDGE_GPIO_CLK      RCC_APB2Periph_GPIOA
#endif

static void uart_configure_pins(void)
{
    GPIO_InitTypeDef gpio;

    gpio.GPIO_Pin   = BRIDGE_UART_TX_PIN;
    gpio.GPIO_Mode  = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BRIDGE_UART_GPIO, &gpio);

    gpio.GPIO_Pin  = BRIDGE_UART_RX_PIN;
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(BRIDGE_UART_GPIO, &gpio);
}

static uint8_t uart_same_frame(const CDC_LINE_CODING *a, const CDC_LINE_CODING *b)
{
    return (uint8_t)(a->bCharFormat == b->bCharFormat
                  && a->bParityType == b->bParityType
                  && a->bDataBits == b->bDataBits);
}

/* Baud-only switch: recompute BRR exactly the way USART_Init() does
 * (ch32v20x_usart.c @ baef005; USART1 hangs off PCLK2) and write it live.
 * A BRR store with UE set takes effect at the next frame boundary, so the
 * byte already in the shift register completes at the old baud instead of
 * being destroyed by USART_DeInit()'s whole-peripheral reset -- which dropped
 * exactly one byte per traffic-coincident switch (B2 stress 2026-10-09:
 * 8/10 frames short at 9600->115200) and broke STCISP's download phase at
 * every baud rate. Verified functionally: any BRR error shows up as total
 * garbage, so the post-flash loopback sweep + B2 10/10 is the proof. */
static void uart_apply_baud_only(uint32_t baud)
{
    RCC_ClocksTypeDef clocks;
    uint64_t          integerdivider;
    uint64_t          tmpreg;
    uint32_t          fractionaldivider;

    RCC_GetClocksFreq(&clocks);
#if defined(BOARD_REIMU)
    /* USART3 hangs off APB1 (PCLK1). */
    integerdivider = ((25ULL * (uint64_t)clocks.PCLK1_Frequency)
                      / (4ULL * (uint64_t)baud));
#else
    integerdivider = ((25ULL * (uint64_t)clocks.PCLK2_Frequency)
                      / (4ULL * (uint64_t)baud));
#endif
    tmpreg = (integerdivider / 100ULL) << 4;
    fractionaldivider = (uint32_t)(integerdivider - (100ULL * (tmpreg >> 4)));
    fractionaldivider = (((fractionaldivider * 16U) + 50U) / 100U);
    if (fractionaldivider > 0xFU)
    {
        tmpreg += 1ULL << 4;
    }
    else
    {
        tmpreg |= fractionaldivider & 0xFU;
    }
    BRIDGE_UART->BRR = (uint16_t)tmpreg;
}

static void uart_apply_coding(const CDC_LINE_CODING *cfg)
{
    USART_InitTypeDef init;

    if (!USB_CDC_LineCodingSupported(cfg))
    {
        return;
    }

    /* The common case -- 8N1 stays 8N1, only the rate changes, which is all
     * a programmer tool like STCISP ever does -- must not touch DeInit. */
    if (uart_same_frame(cfg, &active_coding))
    {
        if (cfg->dwDTERate != active_coding.dwDTERate)
        {
            uart_apply_baud_only(cfg->dwDTERate);
        }
        active_coding = *cfg;
        return;
    }

    USART_StructInit(&init);
    init.USART_BaudRate            = cfg->dwDTERate;
    init.USART_HardwareFlowControl = 0U;
    init.USART_WordLength          = cfg->bParityType == 0U
                                    ? USART_WordLength_8b
                                    : USART_WordLength_9b;

    switch (cfg->bCharFormat)
    {
        case 0U: init.USART_StopBits = USART_StopBits_1; break;
        case 1U: init.USART_StopBits = USART_StopBits_1_5; break;
        case 2U: init.USART_StopBits = USART_StopBits_2; break;
        default: return;
    }

    switch (cfg->bParityType)
    {
        case 0U: init.USART_Parity = USART_Parity_No; break;
        case 1U: init.USART_Parity = USART_Parity_Odd; break;
        case 2U: init.USART_Parity = USART_Parity_Even; break;
        default: return;
    }

    init.USART_Mode = USART_Mode_Tx | USART_Mode_Rx;

    /* This function is only used after UART_DMA_Init() has completed. */
    UART_DMA_Stop();
    USART_DeInit(BRIDGE_UART);
    uart_configure_pins();
    USART_Init(BRIDGE_UART, &init);
    USART_Cmd(BRIDGE_UART, ENABLE);
    UART_DMA_Init();
    UART_DMA_Start();
    active_coding = *cfg;
}

void UART_Bridge_Init(void)
{
    RCC_APB2PeriphClockCmd(BRIDGE_GPIO_CLK, ENABLE);
#if defined(BOARD_REIMU)
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, ENABLE);
#else
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);
#endif

    /* Initial bring-up is separate from reconfiguration: DMA_Stop/Start is
     * only valid after the DMA channel has been initialized. */
    uart_configure_pins();
    USART_DeInit(BRIDGE_UART);
    {
        USART_InitTypeDef init;
        USART_StructInit(&init);
        init.USART_BaudRate            = active_coding.dwDTERate;
        init.USART_HardwareFlowControl = 0U;
        init.USART_WordLength          = USART_WordLength_8b;
        init.USART_StopBits            = USART_StopBits_1;
        init.USART_Parity               = USART_Parity_No;
        init.USART_Mode                 = USART_Mode_Tx | USART_Mode_Rx;
        USART_Init(BRIDGE_UART, &init);
    }
    USART_Cmd(BRIDGE_UART, ENABLE);
    UART_DMA_Init();
    UART_DMA_Start();
}

static uint8_t uart_dma_to_rx_ring(uint16_t budget)
{
    uint8_t block[BRIDGE_CHUNK];
    uint16_t handled = 0U;

    while (handled < budget)
    {
        uint16_t head = rx_head;
        uint16_t room = (uint16_t)(BRIDGE_RING_SIZE - 1U
                                   - ((head - rx_tail) & BRIDGE_RING_MASK));
        uint16_t got;
        uint16_t accepted;
        uint16_t first;

        if (room == 0U)
        {
            return 0U;
        }
        got = UART_DMA_Read(block, sizeof(block));
        if (got == 0U)
        {
            return 1U;
        }
        accepted = got < room ? got : room;
        if (accepted < got)
        {
            rx_overrun += (uint32_t)(got - accepted);
        }
        if (accepted == 0U)
        {
            handled = (uint16_t)(handled + got);
            return 0U;
        }

        first = (uint16_t)(BRIDGE_RING_SIZE - head);
        if (first > accepted)
        {
            first = accepted;
        }
        memcpy(&rx_ring[head], block, first);
        if (accepted > first)
        {
            memcpy(rx_ring, &block[first], (size_t)(accepted - first));
        }
        BARRIER();
        rx_head = (uint16_t)((head + accepted) & BRIDGE_RING_MASK);
        handled = (uint16_t)(handled + got);
        if (got < sizeof(block))
        {
            return (uint8_t)(UART_DMA_Available() == 0U);
        }
    }

    return (uint8_t)(UART_DMA_Available() == 0U);
}

static void bridge_pump_to_host(void)
{
    uint16_t handled = 0U;

    while (handled < BRIDGE_CHUNK && rx_tail != rx_head)
    {
        uint16_t avail = (uint16_t)((rx_head - rx_tail) & BRIDGE_RING_MASK);
        uint16_t first = (uint16_t)(BRIDGE_RING_SIZE - rx_tail);
        uint16_t taken;

        if (first > avail) first = avail;
        if (first > (uint16_t)(BRIDGE_CHUNK - handled))
            first = (uint16_t)(BRIDGE_CHUNK - handled);
        taken = USB_CDC_PushTx(&rx_ring[rx_tail], first);
        rx_tail = (uint16_t)((rx_tail + taken) & BRIDGE_RING_MASK);
        handled = (uint16_t)(handled + taken);
        if (taken < first) break;
    }

    if (rx_tail != rx_head)
    {
        tx_starved++;
    }
}

static void bridge_pump_to_target(void)
{
    uint8_t block[BRIDGE_CHUNK];
    uint16_t room = (uint16_t)(BRIDGE_RING_SIZE - 1U
                               - ((tx_head - tx_tail) & BRIDGE_RING_MASK));
    uint16_t got;
    uint16_t first;
    uint16_t sent = 0U;

    if (room != 0U)
    {
        uint16_t want = room < BRIDGE_CHUNK ? room : BRIDGE_CHUNK;
        got = USB_CDC_RxTake(block, want);
        first = (uint16_t)(BRIDGE_RING_SIZE - tx_head);
        if (first > got) first = got;
        memcpy(&tx_ring[tx_head], block, first);
        if (got > first) memcpy(tx_ring, &block[first], (size_t)(got - first));
        BARRIER();
        tx_head = (uint16_t)((tx_head + got) & BRIDGE_RING_MASK);
    }

    while (sent < BRIDGE_CHUNK && tx_tail != tx_head)
    {
        if ((BRIDGE_UART->STATR & USART_STATR_TXE) == 0U)
        {
            break;
        }
        BRIDGE_UART->DATAR = tx_ring[tx_tail];
        tx_tail = (uint16_t)((tx_tail + 1U) & BRIDGE_RING_MASK);
        sent++;
    }
}

void UART_Bridge_Service(void)
{
    CDC_LINE_CODING want;
    uint32_t generation;
    uint8_t dma_recovered;

    /* Drain the complete DMA backlog before a coding reset. If the bridge RX
     * ring cannot hold it, defer the reset rather than discard DMA bytes. */
    dma_recovered = uart_dma_to_rx_ring(BRIDGE_CHUNK);
    if (dma_recovered != 0U
        && tx_head == tx_tail && (BRIDGE_UART->STATR & USART_STATR_TC) != 0U
        && USB_CDC_GetLineCodingSnapshot(&want, &generation)
        && generation != applied_coding_generation)
    {
        uart_apply_coding(&want);
        applied_coding_generation = generation;
    }
    bridge_pump_to_host();
    bridge_pump_to_target();
}

uint32_t UART_Bridge_GetRxOverrun(void)
{
    return rx_overrun;
}

uint32_t UART_Bridge_GetTxDropped(void)
{
    return tx_starved;
}

#endif /* REIMU_CDC_VCP */
