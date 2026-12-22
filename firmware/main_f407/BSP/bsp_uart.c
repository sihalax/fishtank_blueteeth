#include "bsp_uart.h"

#include <stddef.h>
#include <stdio.h>

/*
 * printf 重定向实现：
 * 采用 ARMCC5 无半主机模式（#pragma import(__use_no_semihosting) + _sys_exit），
 * 不依赖勾选 MicroLIB；若后续改用 MicroLIB，可直接使用 fputc 并移除本段桩代码。
 */
#if defined(__CC_ARM)
#pragma import(__use_no_semihosting)

struct __FILE {
    int handle;
};

FILE __stdout;

void _sys_exit(int x)
{
    (void)x;
}

void _ttywrch(int ch)
{
    (void)ch;
}
#endif

/* 串口整行接收回调与行缓冲（仅在 USART3 中断内写入） */
static uart_line_cb_t s_line_cb = NULL;
static char           s_rx_buf[BSP_UART_LINE_MAX];
static uint16_t       s_rx_len  = 0U;

int fputc(int ch, FILE *f)
{
    (void)f;
    USART_SendData(USART3, (uint8_t)ch);
    while (USART_GetFlagStatus(USART3, USART_FLAG_TXE) == RESET) {
    }
    return ch;
}

void bsp_uart_set_line_callback(uart_line_cb_t cb)
{
    s_line_cb = cb;
}

void bsp_uart_init(uint32_t baudrate)
{
    GPIO_InitTypeDef  gpio;
    USART_InitTypeDef usart;
    NVIC_InitTypeDef  nvic;

    /* USART3 挂在 APB1 总线，引脚 PB10(TX) / PB11(RX) */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, ENABLE);

    GPIO_PinAFConfig(GPIOB, GPIO_PinSource10, GPIO_AF_USART3);
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource11, GPIO_AF_USART3);

    gpio.GPIO_Pin   = GPIO_Pin_10 | GPIO_Pin_11;
    gpio.GPIO_Mode  = GPIO_Mode_AF;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOB, &gpio);

    usart.USART_BaudRate            = baudrate;
    usart.USART_WordLength          = USART_WordLength_8b;
    usart.USART_StopBits            = USART_StopBits_1;
    usart.USART_Parity              = USART_Parity_No;
    usart.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    usart.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART3, &usart);

    /* 开启接收非空中断，配合 NVIC 优先级 >= 5 满足 FreeRTOS FromISR 调用要求 */
    USART_ITConfig(USART3, USART_IT_RXNE, ENABLE);

    nvic.NVIC_IRQChannel                   = USART3_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 6;
    nvic.NVIC_IRQChannelSubPriority        = 0;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    USART_Cmd(USART3, ENABLE);
}

/* USART3 中断服务函数：逐字节攒行，遇 \r 或 \n 触发回调投递给上层 CLI */
void USART3_IRQHandler(void)
{
    if (USART_GetITStatus(USART3, USART_IT_RXNE) != RESET ||
        USART_GetFlagStatus(USART3, USART_FLAG_ORE) != RESET) {
        char ch = (char)USART_ReceiveData(USART3); /* 读 DR 自动清 RXNE 与 ORE */

        if (ch == '\r' || ch == '\n') {
            if (s_rx_len > 0U) {
                s_rx_buf[s_rx_len] = '\0';
                if (s_line_cb != NULL) {
                    s_line_cb(s_rx_buf);
                }
                s_rx_len = 0U;
            }
        } else if (s_rx_len < (BSP_UART_LINE_MAX - 1U)) {
            s_rx_buf[s_rx_len++] = ch;
        }
    }
}
