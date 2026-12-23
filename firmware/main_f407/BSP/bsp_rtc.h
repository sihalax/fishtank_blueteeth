#ifndef BSP_RTC_H
#define BSP_RTC_H

#include <stdbool.h>
#include <stdint.h>

/*
 * [成员 C 负责] STM32F407 片上硬件 RTC 驱动（供 LCD 时钟与每日定时投喂共用）。
 * 优先使用板载 32.768 kHz 外部 LSE 晶振；若 500ms 未起振自动回退内部 LSI，绝不卡死。
 */

/* 初始化硬件 RTC（带备份寄存器判重：有纽扣电池断电照走，首次上电默认 07:59:30） */
void bsp_rtc_init(void);

/* 设置当前时分秒（24 小时制：hour 0~23, min 0~59, sec 0~59），合法返回 true */
bool bsp_rtc_set_time(uint8_t hour, uint8_t min, uint8_t sec);

/* 读取当前时分秒（自动读取日期寄存器解锁 STM32F4 影子寄存器，防止时间卡住） */
void bsp_rtc_get_time(uint8_t *hour, uint8_t *min, uint8_t *sec);

#endif /* BSP_RTC_H */
