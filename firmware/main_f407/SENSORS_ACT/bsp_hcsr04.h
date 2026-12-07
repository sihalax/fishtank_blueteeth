#ifndef BSP_HCSR04_H
#define BSP_HCSR04_H

#include "sensors_act_if.h"

/*
 * [成员 B 负责] HC-SR04 超声波液位测距驱动（TIM4_CH1 / PB6 输入捕获 + 5 点中值滤波）。
 */
void bsp_hcsr04_init(void);

#endif /* BSP_HCSR04_H */
