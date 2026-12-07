#include "bsp_dwt.h"

#include "stm32f4xx.h"

/*
 * [成员 B 负责] DWT 微秒延时默认桩实现，待阶段 2 启用 CoreDebug->DEMCR 与 DWT->CYCCNT。
 */
void bsp_dwt_init(void)
{
}

void bsp_delay_us(uint32_t us)
{
    (void)us;
}
