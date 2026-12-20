#include <stdint.h>
#include <stdio.h>
#include "stm32f4xx.h"

#include "diag_task.h"

#include "control_task.h"

/*
 * [成员 C 负责] 系统诊断任务。
 * 第 1 步：心跳汇总骨架。
 * 第 5 步：接入 IWDG 独立看门狗喂狗（5 任务心跳全齐才喂）与定时栈高水位监控。
 */

/* IWDG 参数：LSI≈32kHz，64分频=500Hz（2ms/tick），重载2000 → 标称超时约 4 秒 */
#define IWDG_PRESCALER_CFG     IWDG_Prescaler_64
#define IWDG_RELOAD_VAL        2000U

#define DIAG_PERIOD_MS         1000U  /* 诊断巡检周期：1 秒 */
#define STACK_REPORT_INTERVAL  10U    /* 每 10 个周期（10 秒）打印一次栈高水位 */

/* 初始化并启动独立看门狗（一旦开启无法软件关闭，只能复位或按时喂狗） */
static void iwdg_init(void)
{
    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable); /* 解锁 PR/RLR 寄存器 */
    IWDG_SetPrescaler(IWDG_PRESCALER_CFG);        /* 64 分频 → 500Hz */
    IWDG_SetReload(IWDG_RELOAD_VAL);              /* 2000 计数 → 约 4s */
    IWDG_ReloadCounter();                         /* 先装一次初值 */
    IWDG_Enable();                                /* 启动看门狗 */
}

/* 安全读取任务栈高水位（历史最小剩余字数，越小越接近栈溢出） */
static unsigned int get_stack_hwm(TaskHandle_t handle)
{
    if (handle == NULL) {
        return 0U;
    }
    return (unsigned int)uxTaskGetStackHighWaterMark(handle);
}

/* 打印 5 个常驻任务栈高水位与系统剩余堆空间 */
static void report_stack_usage(void)
{
    printf("[DIAG] stack_free(words): ctrl=%u sens=%u cli=%u diag=%u lcd=%u | heap=%uB\r\n",
           get_stack_hwm(xControlTaskHandle),
           get_stack_hwm(xSensorTaskHandle),
           get_stack_hwm(xCliTaskHandle),
           get_stack_hwm(xDiagTaskHandle),
           get_stack_hwm(xLcdTaskHandle),
           (unsigned int)xPortGetFreeHeapSize());
}

static void diag_task(void *pvParameters)
{
    TickType_t  last_wake = xTaskGetTickCount();
    uint32_t  sec_cnt = 0U;
    EventBits_t bits;
    (void)pvParameters;

    /* 检查上次复位是否由 IWDG 触发，方便第 4 周故障注入验收 */
    if (RCC_GetFlagStatus(RCC_FLAG_IWDGRST) != RESET) {
        printf("[DIAG] WARNING: last reset caused by IWDG!\r\n");
        RCC_ClearFlag();
    }

    /* 调度器跑起来后再开看门狗，避免启动阶段误复位 */
    iwdg_init();

    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(DIAG_PERIOD_MS));

        /* 先给自己打卡，再统一检查 5 个任务是否全员在线 */
        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_DIAG);
        bits = xEventGroupGetBits(xHeartbeatGroup);

        if ((bits & HEARTBEAT_ALL) == HEARTBEAT_ALL) {
            IWDG_ReloadCounter();                        /* 全员到齐 → 喂狗 */
            xEventGroupClearBits(xHeartbeatGroup, HEARTBEAT_ALL);
        } else {
            /* 缺心跳时不喂狗也不清位：相位差下秒会补齐，真卡死则 4s 后复位 */
            printf("[DIAG] heartbeat missing! mask=0x%02lX (need 0x%02lX)\r\n",
                   (unsigned long)(HEARTBEAT_ALL & ~bits),
                   (unsigned long)HEARTBEAT_ALL);
        }

        /* 每 10 秒打印一次各任务栈高水位 */
        sec_cnt++;
        if (sec_cnt >= STACK_REPORT_INTERVAL) {
            sec_cnt = 0U;
            report_stack_usage();
        }
    }
}

void diag_task_init(void)
{
    BaseType_t ret = xTaskCreate(diag_task, "diag",
                                 DIAG_TASK_STACK, NULL, DIAG_TASK_PRIO,
                                 &xDiagTaskHandle);
    if (ret != pdPASS) {
        printf("[FATAL] create diag_task failed\r\n");
    }
}
