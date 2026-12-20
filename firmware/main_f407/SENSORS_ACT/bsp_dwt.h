#ifndef BSP_DWT_H
#define BSP_DWT_H

#include <stdint.h>
#include <stdbool.h>

/*
 * [成员 B 负责] 基于 Cortex-M4 DWT->CYCCNT 周期计数器的精准微秒延时（不占用定时器）。
 */
void bsp_dwt_init(void);
uint32_t bsp_dwt_now(void);
bool bsp_dwt_elapsed_us(uint32_t started, uint32_t duration_us);
void bsp_delay_us(uint32_t us);

#endif /* BSP_DWT_H */
