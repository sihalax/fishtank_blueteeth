#ifndef BSP_BOARD_B_H
#define BSP_BOARD_B_H

#include "stm32f4xx_conf.h"

/* Draft pins from the member-B manual. Enable only after checking the board
 * and coordinating TIM4 with member A. Keep power outputs disabled until
 * the module polarities and independent heater interlock are verified. */
#ifndef BSP_B_SENSOR_GPIO_ENABLED
#define BSP_B_SENSOR_GPIO_ENABLED 0
#endif
#ifndef BSP_B_DS18B20_ENABLED
#define BSP_B_DS18B20_ENABLED BSP_B_SENSOR_GPIO_ENABLED
#endif
#ifndef BSP_B_TDS_ENABLED
#define BSP_B_TDS_ENABLED BSP_B_SENSOR_GPIO_ENABLED
#endif
#ifndef BSP_B_HCSR04_ENABLED
#define BSP_B_HCSR04_ENABLED BSP_B_SENSOR_GPIO_ENABLED
#endif
/* A shared TIM4 vector can call bsp_hcsr04_irq_handler() for channel 1. */
#ifndef BSP_B_TIM4_OWNS_IRQ
#define BSP_B_TIM4_OWNS_IRQ 1
#endif
#ifndef BSP_B_SAFETY_IO_ENABLED
#define BSP_B_SAFETY_IO_ENABLED BSP_B_SENSOR_GPIO_ENABLED
#endif
#ifndef BSP_B_POWER_GPIO_ENABLED
#define BSP_B_POWER_GPIO_ENABLED 0
#endif

/* Heater relay input polarity, independent of the normally-open contacts. */
#ifndef BSP_B_HEATER_ACTIVE_HIGH
#define BSP_B_HEATER_ACTIVE_HIGH 1
#endif

#endif
