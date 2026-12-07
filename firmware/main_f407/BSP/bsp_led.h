#ifndef BSP_LED_H
#define BSP_LED_H

#include "stm32f4xx.h"

/*
 * 野火霸天虎 V2 板载 RGB LED（PF6 / PF7 / PF8，跳帽 J73）。
 * 说明：按常见共阳接法默认低电平点亮，具体有效电平待上板确认。
 */
typedef enum {
    BSP_LED_RED = 0,
    BSP_LED_GREEN,
    BSP_LED_BLUE
} bsp_led_id_t;

void bsp_led_init(void);
void bsp_led_on(bsp_led_id_t led);
void bsp_led_off(bsp_led_id_t led);
void bsp_led_toggle(bsp_led_id_t led);

#endif /* BSP_LED_H */
