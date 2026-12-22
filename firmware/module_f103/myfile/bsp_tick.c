#include "bsp_tick.h"

#include "stm32f10x.h"

/* 系统上电累计毫秒计数（在 SysTick_Handler 中每 1 ms 加 1） */
static volatile uint32_t s_tick_ms = 0U;

/*
 * 初始化 SysTick 为 1000 Hz（1 ms/tick）。
 * 依赖 SystemCoreClock 已更新为 72 MHz。
 */
void bsp_tick_init(void)
{
    s_tick_ms = 0U;
    (void)SysTick_Config(SystemCoreClock / 1000U);
}

/*
 * 获取当前系统毫秒时间戳（单位：ms）。
 */
uint32_t bsp_millis(void)
{
    return s_tick_ms;
}

/*
 * 阻塞等待指定毫秒数（仅在初始化阶段短用）。
 */
void bsp_delay_ms(uint32_t ms)
{
    uint32_t start = s_tick_ms;
    while ((uint32_t)(s_tick_ms - start) < ms) {
    }
}

/*
 * Cortex-M3 SysTick 1 ms 中断服务函数。
 */
void SysTick_Handler(void)
{
    s_tick_ms++;
}