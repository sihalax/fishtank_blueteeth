#ifndef BSP_SAFETY_IO_H
#define BSP_SAFETY_IO_H

#include "sensors_act_if.h"

/*
 * [成员 B 负责] 漏水检测（外接 1 MΩ 上拉）与浮球低水位开关消抖输入驱动。
 */
void bsp_safety_io_init(void);

#endif /* BSP_SAFETY_IO_H */
