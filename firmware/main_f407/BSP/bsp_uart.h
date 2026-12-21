#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdint.h>
#include "stm32f4xx.h"

/* 单行接收缓冲区最大字节数（含末尾 '\0'），与 CLI 行队列元素大小对齐 */
#define BSP_UART_LINE_MAX  64U

/* 整行接收回调类型：USART1 收到以 \r 或 \n 结尾的一行后在中断中触发 */
typedef void (*uart_line_cb_t)(const char *line);

/*
 * 调试/CLI/蓝牙串口驱动：USART1（PA9 TX / PA10 RX），默认 115200 8N1。
 * 注意：
 *   - 使用板载 CH340 时插回霸天虎 V2 的 J80/J81 跳帽；
 *   - 改接蓝牙透传模块时需拔掉 J80/J81 跳帽，避免总线冲突。
 */
void bsp_uart_init(uint32_t baudrate);

/* 注册整行接收回调（解耦 BSP 与应用层，传 NULL 可取消注册） */
void bsp_uart_set_line_callback(uart_line_cb_t cb);

#endif /* BSP_UART_H */
