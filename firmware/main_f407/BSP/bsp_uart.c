#include "bsp_uart.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

/*
 * printf 重定向实现：
 * 采用 ARMCC5 无半主机模式（#pragma import(__use_no_semihosting) + _sys_exit），
 * 不依赖勾选 MicroLIB。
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

#define BSP_UART_ENABLE_U1 ((BSP_UART_DUAL_MODE != 0U) || (BSP_UART_PORT == 1U))
#define BSP_UART_ENABLE_U3 ((BSP_UART_DUAL_MODE != 0U) || (BSP_UART_PORT == 3U))

#if (!BSP_UART_ENABLE_U1 && !BSP_UART_ENABLE_U3)
#error "Unsupported UART config: enable BSP_UART_DUAL_MODE or set BSP_UART_PORT to 1U/3U"
#endif

typedef struct {
    char     buf[BSP_UART_LINE_MAX];
    uint16_t len;
} uart_rx_state_t;

/* 串口整行接收回调、printf 发送互斥锁与各端口独立行缓冲（互不干扰） */
static uart_line_cb_t    s_line_cb       = NULL;
static SemaphoreHandle_t s_uart_tx_mutex = NULL;
static bool              s_uart_init     = false;

#if BSP_UART_ENABLE_U1
static uart_rx_state_t s_rx_u1;
#endif
#if BSP_UART_ENABLE_U3
static uart_rx_state_t s_rx_u3;
#endif

static void uart_putc_sync(USART_TypeDef *usart, uint8_t ch)
{
    while (USART_GetFlagStatus(usart, USART_FLAG_TXE) == RESET) {
    }
    USART_SendData(usart, ch);
}

int fputc(int ch, FILE *f)
{
    (void)f;
    if (!s_uart_init) {
        return ch;
    }

#if BSP_UART_ENABLE_U1
    uart_putc_sync(USART1, (uint8_t)ch);
#endif
#if BSP_UART_ENABLE_U3
    uart_putc_sync(USART3, (uint8_t)ch);
#endif
    return ch;
}

#if defined(__CC_ARM)
extern int $Super$$_printf_char_file(uint32_t r0, uint32_t r1, uint32_t r2);

/*
 * 拦截 ARMCC5 底层 _printf_char_file，按整条 printf 粒度加 FreeRTOS 互斥锁，
 * 彻底杜绝多任务并发调用 printf 时中文 UTF-8 字节交叉撕裂成乱码。
 */
int $Sub$$_printf_char_file(uint32_t r0, uint32_t r1, uint32_t r2)
{
    bool taken = false;
    int  ret;

    if ((s_uart_tx_mutex != NULL) &&
        (__get_PRIMASK() == 0U) &&
        (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) &&
        (xPortIsInsideInterrupt() == pdFALSE)) {
        if (xSemaphoreTake(s_uart_tx_mutex, pdMS_TO_TICKS(100U)) == pdTRUE) {
            taken = true;
        }
    }

    ret = $Super$$_printf_char_file(r0, r1, r2);

    if (taken) {
        (void)xSemaphoreGive(s_uart_tx_mutex);
    }
    return ret;
}
#endif

void bsp_uart_set_line_callback(uart_line_cb_t cb)
{
    s_line_cb = cb;
}

/* 通用串口硬件初始化：配置 GPIO 复用上拉（防未接线引脚悬空乱码）、8N1 与 RXNE 中断 */
static void uart_hw_init(USART_TypeDef *usart,
                         GPIO_TypeDef *gpio_port,
                         uint32_t gpio_clk,
                         uint16_t tx_pin_src,
                         uint16_t rx_pin_src,
                         uint32_t gpio_pins,
                         uint8_t gpio_af,
                         uint8_t irqn,
                         uint32_t baudrate)
{
    GPIO_InitTypeDef  gpio;
    USART_InitTypeDef cfg;
    NVIC_InitTypeDef  nvic;

    RCC_AHB1PeriphClockCmd(gpio_clk, ENABLE);

    GPIO_PinAFConfig(gpio_port, tx_pin_src, gpio_af);
    GPIO_PinAFConfig(gpio_port, rx_pin_src, gpio_af);

    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin   = gpio_pins;
    gpio.GPIO_Mode  = GPIO_Mode_AF;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(gpio_port, &gpio);

    USART_StructInit(&cfg);
    cfg.USART_BaudRate            = baudrate;
    cfg.USART_WordLength          = USART_WordLength_8b;
    cfg.USART_StopBits            = USART_StopBits_1;
    cfg.USART_Parity              = USART_Parity_No;
    cfg.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    cfg.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(usart, &cfg);

    /* 开启接收非空中断，配合 NVIC 优先级 >= 5 满足 FreeRTOS FromISR 调用要求 */
    USART_ITConfig(usart, USART_IT_RXNE, ENABLE);

    nvic.NVIC_IRQChannel                   = irqn;
    nvic.NVIC_IRQChannelPreemptionPriority = 6;
    nvic.NVIC_IRQChannelSubPriority        = 0;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    USART_Cmd(usart, ENABLE);
}

void bsp_uart_init(uint32_t baudrate)
{
#if BSP_UART_ENABLE_U1
    s_rx_u1.len = 0U;
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);
    uart_hw_init(USART1,
                 GPIOA, RCC_AHB1Periph_GPIOA,
                 GPIO_PinSource9, GPIO_PinSource10,
                 GPIO_Pin_9 | GPIO_Pin_10,
                 GPIO_AF_USART1,
                 (uint8_t)USART1_IRQn,
                 baudrate);
#endif

#if BSP_UART_ENABLE_U3
    s_rx_u3.len = 0U;
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, ENABLE);
    uart_hw_init(USART3,
                 GPIOB, RCC_AHB1Periph_GPIOB,
                 GPIO_PinSource10, GPIO_PinSource11,
                 GPIO_Pin_10 | GPIO_Pin_11,
                 GPIO_AF_USART3,
                 (uint8_t)USART3_IRQn,
                 BSP_UART_U3_BAUDRATE);
#endif

    if (s_uart_tx_mutex == NULL) {
        s_uart_tx_mutex = xSemaphoreCreateMutex();
    }

    s_uart_init = true;
}

/* 串口接收中断公共处理：逐字节攒行，遇 \r 或 \n 触发回调投递给上层 CLI */
static void uart_rx_irq_process(USART_TypeDef *usart, uart_rx_state_t *st)
{
    if (USART_GetITStatus(usart, USART_IT_RXNE) != RESET ||
        USART_GetFlagStatus(usart, USART_FLAG_ORE) != RESET) {
        char ch = (char)USART_ReceiveData(usart); /* 读 DR 自动清 RXNE 与 ORE */

        if (ch == '\r' || ch == '\n') {
            if (st->len > 0U) {
                st->buf[st->len] = '\0';
                if (s_line_cb != NULL) {
                    s_line_cb(st->buf);
                }
                st->len = 0U;
            }
        } else if ((ch != '\0') && (st->len < (BSP_UART_LINE_MAX - 1U))) {
            st->buf[st->len++] = ch;
        }
    }
}

#if BSP_UART_ENABLE_U1
/* USART1 中断服务函数（板载 CH340 USB-UART） */
void USART1_IRQHandler(void)
{
    uart_rx_irq_process(USART1, &s_rx_u1);
}
#endif

#if BSP_UART_ENABLE_U3
/* USART3 中断服务函数（PB10 TX / PB11 RX） */
void USART3_IRQHandler(void)
{
    uart_rx_irq_process(USART3, &s_rx_u3);
}
#endif

