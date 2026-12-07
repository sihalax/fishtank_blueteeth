#ifndef BSP_DS18B20_H
#define BSP_DS18B20_H

#include "sensors_act_if.h"

/*
 * [成员 B 负责] DS18B20 1-Wire 防水温度传感器驱动（含临界区时序保护与 CRC8 校验）。
 */
void bsp_ds18b20_init(void);

#endif /* BSP_DS18B20_H */
