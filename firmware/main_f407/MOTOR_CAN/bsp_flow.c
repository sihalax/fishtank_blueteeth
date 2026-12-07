#include "bsp_flow.h"

/*
 * [成员 A 负责] 流量计驱动默认桩实现，待阶段 4 按 TIM4_CH2 输入捕获补全。
 */
void bsp_flow_init(void)
{
}

float bsp_flow_get_filtered_lpm(void)
{
    return 0.0f;
}
