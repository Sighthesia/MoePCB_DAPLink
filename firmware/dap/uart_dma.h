#ifndef REIMU_UART_DMA_H
#define REIMU_UART_DMA_H

#include "ch32v20x.h"
#include "ch32v20x_dma.h"

#define UART_DMA_RX_BUFFER_SIZE 512U
#define UART_DMA_RX_CHANNEL DMA1_Channel5
#define UART_DMA_RX_REQUEST USART_DMAReq_Rx
#define UART_DMA_RX_MASK (UART_DMA_RX_BUFFER_SIZE - 1U)

void UART_DMA_Init(void);
void UART_DMA_Stop(void);
void UART_DMA_Start(void);
uint16_t UART_DMA_Read(uint8_t *dst, uint16_t max_len);
uint16_t UART_DMA_Available(void);
uint32_t UART_DMA_GetDropped(void);
uint16_t UART_DMA_GetCounter(void);
uint16_t UART_DMA_GetWritePos(void);

#endif
