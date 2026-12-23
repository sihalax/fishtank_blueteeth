#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdint.h>
#include "stm32f4xx.h"

/*
 * 调试/CLI 串口端口模式：
 *   BSP_UART_DUAL_MODE == 0U : 单口模式（默认 1U = USART1 PA9/PA10 板载 USB-CH340）。
 *   BSP_UART_DUAL_MODE == 1U : USART1 与 USART3 同时使能作 CLI 串口。
 */
#ifndef BSP_UART_DUAL_MODE
#define BSP_UART_DUAL_MODE 1U
#endif

#ifndef BSP_UART_PORT
#define BSP_UART_PORT      1U
#endif

/* USART3 (HC-05 蓝牙) 波特率：推荐 AT 改为 115200；若不改 AT 直接用出厂默认，改为 9600U */
#ifndef BSP_UART_U3_BAUDRATE
#define BSP_UART_U3_BAUDRATE 115200U
#endif

/* 单行接收缓冲区最大字节数（含末尾 '\0'），与 CLI 行队列元素大小对齐 */
#define BSP_UART_LINE_MAX  64U

/* 整行接收回调类型：收到以 \r 或 \n 结尾的一行后在中断中触发 */
typedef void (*uart_line_cb_t)(const char *line);

/*
 * 调试/CLI 串口驱动：默认 115200 8N1（USART1 PA9/PA10）。
 */
void bsp_uart_init(uint32_t baudrate);

/* 注册整行接收回调（解耦 BSP 与应用层，传 NULL 可取消注册） */
void bsp_uart_set_line_callback(uart_line_cb_t cb);

#endif /* BSP_UART_H */

