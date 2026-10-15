/*
 * BLE interrupt bridge for the CH32V208 D8W runtime.
 *
 * Reference: WCH's BLE_UART example, ch32v20x_it.c, from
 * https://github.com/openwch/ch32v20x
 *
 * The startup vector provides a weak BB_IRQHandler that spins forever. BLE
 * targets must provide the strong bridge below so radio events reach the WCH
 * stack. This file is included only by BLE targets.
 */
#include "wchble.h"

void BB_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void BB_IRQHandler(void)
{
    BB_IRQLibHandler();
}
