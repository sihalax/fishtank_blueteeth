#ifndef BSP_TICK_H
#define BSP_TICK_H

#include <stdint.h>

/*
 * [成员 A 负责] F103 SysTick 1 ms 系统时基（裸机非阻塞定时基础）。
 */

/* 初始化 SysTick 为 1 ms 中断节拍 */
void     bsp_tick_init(void);

/* 获取自上电以来的单调毫秒计数（32 位无符号，支持差值回绕安全） */
uint32_t bsp_millis(void);

/* 阻塞毫秒延时（仅限启动初始化阶段使用，运行态严禁长阻塞） */
void     bsp_delay_ms(uint32_t ms);

#endif /* BSP_TICK_H */