#include "uart_dma.h"
#include <string.h>

static uint8_t dma_rx_buffer[UART_DMA_RX_BUFFER_SIZE] __attribute__((aligned(4)));
static volatile uint16_t dma_read_pos;
/* Pure DMA polling cannot observe a complete lap. This stays zero until a
 * software-ring stage owns and can account for drops. */
static volatile uint32_t dma_dropped;

void UART_DMA_Init(void)
{
    DMA_InitTypeDef init;

    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);
    DMA_DeInit(UART_DMA_RX_CHANNEL);
    DMA_StructInit(&init);
    init.DMA_PeripheralBaseAddr = (uint32_t)&UART_DMA_PERIPH->DATAR;
    init.DMA_MemoryBaseAddr = (uint32_t)dma_rx_buffer;
    init.DMA_DIR = DMA_DIR_PeripheralSRC;
    init.DMA_BufferSize = UART_DMA_RX_BUFFER_SIZE;
    init.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    init.DMA_MemoryInc = DMA_MemoryInc_Enable;
    init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
    init.DMA_MemoryDataSize = DMA_MemoryDataSize_Byte;
    init.DMA_Mode = DMA_Mode_Circular;
    init.DMA_Priority = DMA_Priority_VeryHigh;
    init.DMA_M2M = DMA_M2M_Disable;
    DMA_Init(UART_DMA_RX_CHANNEL, &init);
    DMA_Cmd(UART_DMA_RX_CHANNEL, ENABLE);
    USART_DMACmd(UART_DMA_PERIPH, UART_DMA_RX_REQUEST, ENABLE);
}

void UART_DMA_Stop(void)
{
    USART_DMACmd(UART_DMA_PERIPH, UART_DMA_RX_REQUEST, DISABLE);
    DMA_Cmd(UART_DMA_RX_CHANNEL, DISABLE);
}

void UART_DMA_Start(void)
{
    DMA_Cmd(UART_DMA_RX_CHANNEL, DISABLE);
    UART_DMA_RX_CHANNEL->MADDR = (uint32_t)dma_rx_buffer;
    DMA_SetCurrDataCounter(UART_DMA_RX_CHANNEL, UART_DMA_RX_BUFFER_SIZE);
    dma_read_pos = 0U;
    dma_dropped = 0U;
    memset(dma_rx_buffer, 0, sizeof(dma_rx_buffer));
    DMA_Cmd(UART_DMA_RX_CHANNEL, ENABLE);
    USART_DMACmd(UART_DMA_PERIPH, UART_DMA_RX_REQUEST, ENABLE);
}

uint16_t UART_DMA_GetCounter(void)
{
    return DMA_GetCurrDataCounter(UART_DMA_RX_CHANNEL);
}

uint16_t UART_DMA_GetWritePos(void)
{
    uint16_t counter = UART_DMA_GetCounter();
    return (uint16_t)((UART_DMA_RX_BUFFER_SIZE - counter) & UART_DMA_RX_MASK);
}

uint16_t UART_DMA_Available(void)
{
    uint16_t write_pos = UART_DMA_GetWritePos();
    return (uint16_t)((write_pos - dma_read_pos) & UART_DMA_RX_MASK);
}

uint16_t UART_DMA_Read(uint8_t *dst, uint16_t max_len)
{
    uint16_t write_pos;
    uint16_t available;
    uint16_t first;
    uint16_t second;

    if (max_len == 0U)
    {
        return 0U;
    }

    /* Polling cannot observe a DMA counter that made a complete lap. The main
     * loop must poll often enough that DMA never laps dma_read_pos by 512 bytes.
     * Therefore a full-wrap loss is not silently converted into a positive
     * count, and pure polling cannot honestly increment dma_dropped for it. */
    write_pos = UART_DMA_GetWritePos();
    available = (uint16_t)((write_pos - dma_read_pos) & UART_DMA_RX_MASK);
    if (available > max_len)
    {
        available = max_len;
    }

    first = available;
    if ((uint16_t)(dma_read_pos + first) > UART_DMA_RX_BUFFER_SIZE)
    {
        first = (uint16_t)(UART_DMA_RX_BUFFER_SIZE - dma_read_pos);
    }
    second = (uint16_t)(available - first);
    if (first != 0U)
    {
        memcpy(dst, &dma_rx_buffer[dma_read_pos], first);
        dma_read_pos = (uint16_t)((dma_read_pos + first) & UART_DMA_RX_MASK);
    }
    if (second != 0U)
    {
        memcpy(&dst[first], dma_rx_buffer, second);
        dma_read_pos = (uint16_t)((dma_read_pos + second) & UART_DMA_RX_MASK);
    }
    return available;
}

uint32_t UART_DMA_GetDropped(void)
{
    return dma_dropped;
}
