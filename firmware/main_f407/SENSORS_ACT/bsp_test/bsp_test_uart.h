#ifndef BSP_TEST_UART_H
#define BSP_TEST_UART_H

#include <stdint.h>

/* The standalone B test always uses the board's CH340 on USART1. */
void bsp_test_uart_init(uint32_t baudrate);

#endif
