#ifndef BSP_ACTUATORS_H
#define BSP_ACTUATORS_H

#include "sensors_act_if.h"

/*
 * [成员 B 负责] 进水泵 MOS、排水泵 MOS、12 V 加热片继电器开关驱动（上电默认关断）。
 */
void bsp_actuators_init(void);

#endif /* BSP_ACTUATORS_H */
