#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdint.h>

/*
 * [成员 A 负责] F103 USART1 调试串口驱动（PA9=TX, PA10=RX，接 CH340 USB-TTL）。
 */

/* 初始化 USART1 为指定波特率（8N1，无流控，并支持 printf 重定向） */
void bsp_uart_init(uint32_t baudrate);

/* 非阻塞读取 1 字节：有新字符返回 0~255，无数据返回 -1 */
int  bsp_uart_getc_nonblock(void);

#endif /* BSP_UART_H */