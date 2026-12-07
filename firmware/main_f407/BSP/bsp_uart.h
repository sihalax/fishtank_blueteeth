#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdint.h>
#include "stm32f4xx.h"

/*
 * 调试串口驱动：USART1（PA9 TX / PA10 RX），115200 8N1。
 * 注意：使用板载 CH340 需插回霸天虎 V2 的 J80/J81 跳帽。
 */
void bsp_uart_init(uint32_t baudrate);

#endif /* BSP_UART_H */
