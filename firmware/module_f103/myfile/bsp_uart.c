#include "bsp_uart.h"

#include <stdio.h>
#include "stm32f10x.h"

/*
 * 初始化 USART1（PA9=TX 复用推挽，PA10=RX 上拉输入，防未插 CH340 时悬空误收乱码）。
 * 参数：baudrate - 波特率（如 115200）。
 */
void bsp_uart_init(uint32_t baudrate)
{
    GPIO_InitTypeDef  gpio_init;
    USART_InitTypeDef usart_init;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1, ENABLE);

    /* PA9: USART1_TX */
    gpio_init.GPIO_Pin   = GPIO_Pin_9;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpio_init);

    /* PA10: USART1_RX 内部上拉，悬空时保持空闲高电平 */
    gpio_init.GPIO_Pin   = GPIO_Pin_10;
    gpio_init.GPIO_Mode  = GPIO_Mode_IPU;
    GPIO_Init(GPIOA, &gpio_init);

    USART_StructInit(&usart_init);
    usart_init.USART_BaudRate            = baudrate;
    usart_init.USART_WordLength          = USART_WordLength_8b;
    usart_init.USART_StopBits            = USART_StopBits_1;
    usart_init.USART_Parity              = USART_Parity_No;
    usart_init.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    usart_init.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART1, &usart_init);

    USART_Cmd(USART1, ENABLE);
}

/*
 * 非阻塞读取串口 1 字节。
 * 返回值：收到字节返回 0~255；接收缓冲区为空返回 -1。
 */
int bsp_uart_getc_nonblock(void)
{
    if (USART_GetFlagStatus(USART1, USART_FLAG_RXNE) != RESET) {
        return (int)(USART_ReceiveData(USART1) & 0x00FFU);
    }
    return -1;
}

/*
 * 标准库 printf 输出重定向（配合 Keil 勾选 Use MicroLIB 使用）。
 */
int fputc(int ch, FILE *f)
{
    (void)f;
    while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {
    }
    USART_SendData(USART1, (uint16_t)(uint8_t)ch);
    return ch;
}