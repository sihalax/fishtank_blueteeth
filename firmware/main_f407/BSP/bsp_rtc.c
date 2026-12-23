#include "bsp_rtc.h"

#include <stddef.h>
#include <stdio.h>
#include "stm32f4xx.h"

/* 备份寄存器魔数：判断 RTC 是否已完成过初始化（有电池时避免复位重置时间） */
#define BSP_RTC_BKP_MAGIC       0x5050U
#define BSP_RTC_CLK_TIMEOUT     2000000U  /* LSE/LSI 启振等待循环上限（防晶振损坏死等） */

/* 首次无电池上电默认时间：07:59:30 */
#define BSP_RTC_DEFAULT_HOUR    7U
#define BSP_RTC_DEFAULT_MIN     59U
#define BSP_RTC_DEFAULT_SEC     30U

static bool s_rtc_ready = false;

void bsp_rtc_init(void)
{
    RTC_InitTypeDef rtc_init;
    uint32_t        timeout;
    bool            use_lse = false;

    /* 1. 使能电源接口时钟并解锁备份域访问 */
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR, ENABLE);
    PWR_BackupAccessCmd(ENABLE);

    /* 2. 若备份寄存器已标记，说明 RTC 正在持续走时，只需等待影子寄存器同步即可 */
    if (RTC_ReadBackupRegister(RTC_BKP_DR0) == BSP_RTC_BKP_MAGIC) {
        RTC_WaitForSynchro();
        s_rtc_ready = true;
        printf("[RTC] resumed from backup domain\r\n");
        return;
    }

    /* 3. 优先尝试起振板载 32.768 kHz LSE 晶振 */
    RCC_LSEConfig(RCC_LSE_ON);
    for (timeout = 0U; timeout < BSP_RTC_CLK_TIMEOUT; timeout++) {
        if (RCC_GetFlagStatus(RCC_FLAG_LSERDY) != RESET) {
            use_lse = true;
            break;
        }
    }

    if (use_lse) {
        RCC_RTCCLKConfig(RCC_RTCCLKSource_LSE);
        rtc_init.RTC_AsynchPrediv = 0x7FU;  /* 128 分频 */
        rtc_init.RTC_SynchPrediv  = 0xFFU;  /* 256 分频 -> 32768 / (128*256) = 1 Hz */
    } else {
        /* LSE 未起振，自动回退内部 32 kHz LSI，确保开机不卡死 */
        RCC_LSEConfig(RCC_LSE_OFF);
        RCC_LSICmd(ENABLE);
        for (timeout = 0U; timeout < BSP_RTC_CLK_TIMEOUT; timeout++) {
            if (RCC_GetFlagStatus(RCC_FLAG_LSIRDY) != RESET) {
                break;
            }
        }
        RCC_RTCCLKConfig(RCC_RTCCLKSource_LSI);
        rtc_init.RTC_AsynchPrediv = 0x7FU;  /* 128 分频 */
        rtc_init.RTC_SynchPrediv  = 0xF9U;  /* 250 分频 -> 32000 / (128*250) = 1 Hz */
    }

    RCC_RTCCLKCmd(ENABLE);
    RTC_WaitForSynchro();

    rtc_init.RTC_HourFormat = RTC_HourFormat_24;
    (void)RTC_Init(&rtc_init);

    s_rtc_ready = true;
    (void)bsp_rtc_set_time(BSP_RTC_DEFAULT_HOUR, BSP_RTC_DEFAULT_MIN, BSP_RTC_DEFAULT_SEC);
    RTC_WriteBackupRegister(RTC_BKP_DR0, BSP_RTC_BKP_MAGIC);

    printf("[RTC] init ok (%s) %02u:%02u:%02u\r\n",
           use_lse ? "LSE" : "LSI",
           (unsigned int)BSP_RTC_DEFAULT_HOUR,
           (unsigned int)BSP_RTC_DEFAULT_MIN,
           (unsigned int)BSP_RTC_DEFAULT_SEC);
}

bool bsp_rtc_set_time(uint8_t hour, uint8_t min, uint8_t sec)
{
    RTC_TimeTypeDef t;

    if (!s_rtc_ready || hour > 23U || min > 59U || sec > 59U) {
        return false;
    }

    PWR_BackupAccessCmd(ENABLE);
    RTC_TimeStructInit(&t);
    t.RTC_H12     = RTC_H12_AM;
    t.RTC_Hours   = hour;
    t.RTC_Minutes = min;
    t.RTC_Seconds = sec;

    return (RTC_SetTime(RTC_Format_BIN, &t) == SUCCESS);
}

void bsp_rtc_get_time(uint8_t *hour, uint8_t *min, uint8_t *sec)
{
    RTC_TimeTypeDef t;
    RTC_DateTypeDef d;

    if (!s_rtc_ready) {
        if (hour != NULL) { *hour = 0U; }
        if (min != NULL)  { *min  = 0U; }
        if (sec != NULL)  { *sec  = 0U; }
        return;
    }

    /* STM32F4 硬件约定：读完 RTC_TR 后必须再读一次 RTC_DR 解锁影子寄存器 */
    RTC_GetTime(RTC_Format_BIN, &t);
    RTC_GetDate(RTC_Format_BIN, &d);
    (void)d;

    if (hour != NULL) { *hour = t.RTC_Hours; }
    if (min != NULL)  { *min  = t.RTC_Minutes; }
    if (sec != NULL)  { *sec  = t.RTC_Seconds; }
}
