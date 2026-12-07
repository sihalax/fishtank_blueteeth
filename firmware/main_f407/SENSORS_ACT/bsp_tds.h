#ifndef BSP_TDS_H
#define BSP_TDS_H

#include "sensors_act_if.h"

/*
 * [成员 B 负责] 模拟 TDS 水质采集驱动（ADC1 / PA5 + DMA2 均值滤波 + 25°C 温度补偿）。
 */
void bsp_tds_init(void);

#endif /* BSP_TDS_H */
