#ifndef REIMU_UART_DMA_H
#define REIMU_UART_DMA_H

#include "ch32v20x.h"
#include "ch32v20x_dma.h"

#define UART_DMA_RX_BUFFER_SIZE 512U
#if defined(BOARD_REIMU)
/* Reimu 2026-12-30 routes H1.2/H1.4 to PB10/PB11 (USART3); USART3_RX is on
 * DMA1_Channel3 per the CH32V20x SDK USART_DMA example. */
#define UART_DMA_PERIPH     USART3
#define UART_DMA_RX_CHANNEL DMA1_Channel3
#else
#define UART_DMA_PERIPH     USART1
#define UART_DMA_RX_CHANNEL DMA1_Channel5
#endif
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
