#ifndef BSP_DWT_H
#define BSP_DWT_H

#include <stdint.h>

/*
 * [成员 B 负责] 基于 Cortex-M4 DWT->CYCCNT 周期计数器的精准微秒延时（不占用定时器）。
 */
void bsp_dwt_init(void);
void bsp_delay_us(uint32_t us);

#endif /* BSP_DWT_H */
