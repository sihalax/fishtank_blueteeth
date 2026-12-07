#ifndef BSP_FLOW_H
#define BSP_FLOW_H

#include <stdint.h>

/*
 * [成员 A 负责] YF-S401 霍尔水流量计输入捕获驱动（TIM4_CH2 / PB7）。
 */
void  bsp_flow_init(void);
float bsp_flow_get_filtered_lpm(void);

#endif /* BSP_FLOW_H */
