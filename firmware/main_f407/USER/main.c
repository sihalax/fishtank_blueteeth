#include <stdio.h>

#include "stm32f4xx.h"
#include "FreeRTOS.h"
#include "task.h"

#include "bsp_led.h"
#include "bsp_uart.h"
#include "bsp_flow.h"
#include "pump_pid.h"
#include "motor_can_if.h"
#include "sys_event_if.h"

/*
 * [整机运行模式开关（单板成品态全部测试桩默认关闭）]
 *   M3_VOFA_FIREWATER_MODE : 0U=完整 A+B+C 单板成品系统；1U=纯净 20 Hz VOFA+ 波形调参
 *   M3_AUTO_DEMO_ENABLE    : 1U=上电自动演示 385 循环泵恒流/造浪；0U=由状态机与 wave 命令控制
 */
#define M3_VOFA_FIREWATER_MODE     0U
#define M3_AUTO_DEMO_ENABLE        0U

/* 造浪测试演示参数（仅开启 M3 演示开关时使用） */
#define M3_TEST_CONST_LPM          0.70f
#define M3_TEST_WAVE_BASE_LPM      0.70f
#define M3_TEST_WAVE_AMP_LPM       0.30f
#define M3_TEST_WAVE_PERIOD_MS     8000U

#define LED_TASK_STACK_WORDS       256U
#define LED_TASK_PRIORITY          1U
#define PUMP_TEST_TASK_STACK_WORDS 384U
#define PUMP_TEST_TASK_PRIORITY    2U

#if (M3_AUTO_DEMO_ENABLE != 0U) || (M3_VOFA_FIREWATER_MODE != 0U)
static const char *pump_mode_to_cn(circ_pump_mode_t mode)
{
    switch (mode) {
        case CIRC_PUMP_MODE_CONST:
            return "恒流";
        case CIRC_PUMP_MODE_WAVE:
            return "造浪";
        case CIRC_PUMP_MODE_OFF:
        default:
            return "停机";
    }
}
#endif

/* 绿灯心跳任务：每 500 ms 翻转一次，每 10 秒输出一次 LED 任务剩余栈高水位 */
static void led_task(void *pvParameters)
{
    uint32_t loop_count = 0U;
    (void)pvParameters;

    for (;;) {
        bsp_led_toggle(BSP_LED_GREEN);
        loop_count++;
#if (M3_VOFA_FIREWATER_MODE == 0U)
        if ((loop_count % 20U) == 0U) {
            UBaseType_t hwm = uxTaskGetStackHighWaterMark(NULL);
            printf("[LED] 系统运行正常，LED 栈高水位 = %u 字\r\n", (unsigned int)hwm);
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

#if (M3_AUTO_DEMO_ENABLE != 0U) || (M3_VOFA_FIREWATER_MODE != 0U)
/* [M2/M3 演示任务] 驱动恒流/造浪并输出中文日志或 VOFA+ FireWater 波形 */
static void pump_m3_test_task(void *pvParameters)
{
    TickType_t last_wake;
    uint32_t   elapsed_ms = 0U;
    uint8_t    stage      = 0U;
    (void)pvParameters;

    vTaskDelay(pdMS_TO_TICKS(1500));

    circ_pump_set_wave_params(M3_TEST_WAVE_BASE_LPM, M3_TEST_WAVE_AMP_LPM, M3_TEST_WAVE_PERIOD_MS);
    circ_pump_set_mode(CIRC_PUMP_MODE_CONST, M3_TEST_CONST_LPM);

#if (M3_VOFA_FIREWATER_MODE == 0U)
    printf("[循环泵 M3] 启动恒流测试，目标=%.2f L/min（10 秒后若未触发干转将自动切入正弦造浪）\r\n",
           (double)M3_TEST_CONST_LPM);
#endif

    last_wake = xTaskGetTickCount();

    for (;;) {
        float            target_lpm = pump_pid_get_target_lpm();
        float            flow_lpm   = circ_pump_get_flow_lpm();
        uint16_t         pwm_pm     = circ_pump_get_pwm_permille();
        bool             dry_latch  = pump_pid_is_dry_run_latched();
        circ_pump_mode_t cur_mode   = pump_pid_get_mode();

        if ((stage == 0U) && (elapsed_ms >= 10000U) && (!dry_latch) &&
            (cur_mode == CIRC_PUMP_MODE_CONST)) {
            stage = 1U;
            circ_pump_set_mode(CIRC_PUMP_MODE_WAVE, M3_TEST_WAVE_BASE_LPM);
#if (M3_VOFA_FIREWATER_MODE == 0U)
            printf("[循环泵 M3] 切换为正弦造浪模式：%.2f ± %.2f L/min，周期 %u ms\r\n",
                   (double)M3_TEST_WAVE_BASE_LPM, (double)M3_TEST_WAVE_AMP_LPM,
                   (unsigned int)M3_TEST_WAVE_PERIOD_MS);
#endif
        }

#if (M3_VOFA_FIREWATER_MODE == 1U)
        printf("%.3f,%.3f,%.1f,%u\r\n",
               (double)target_lpm, (double)flow_lpm,
               (double)((float)pwm_pm * 0.1f), dry_latch ? 1U : 0U);
        elapsed_ms += 50U;
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(50));
#else
        printf("[循环泵 M3] 模式=%s | 目标=%.2f L/min | 实测=%.2f L/min | PWM=%u‰ | 脉冲=%lu | 干转=%s\r\n",
               pump_mode_to_cn(cur_mode), (double)target_lpm, (double)flow_lpm,
               (unsigned int)pwm_pm, (unsigned long)bsp_flow_get_pulse_count(),
               dry_latch ? "是" : "否");
        elapsed_ms += 500U;
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(500));
#endif
    }
}
#endif

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    printf("[致命错误] 任务栈溢出: %s\r\n", (pcTaskName != NULL) ? pcTaskName : "未知任务");
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    printf("[致命错误] FreeRTOS 内存分配失败!\r\n");
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

int main(void)
{
    BaseType_t ret;

    /* FreeRTOS 要求全部 4 位用于抢占优先级，不设子优先级 */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4);

    bsp_led_init();
    bsp_uart_init(115200U);

#if (M3_VOFA_FIREWATER_MODE == 0U)
    printf("智能鱼缸单板系统启动，系统主频=%u Hz (USART1 USB串口通信 + PE5 本地蠕动泵)\r\n",
           (unsigned int)SystemCoreClock);
    /* 启动 A+B+C 全套任务：5 路传感器、状态机、CLI、LCD、IWDG、循环泵 PID 与 PE5 蠕动泵 */
    sys_ui_start();
#else
    motor_can_init();
#endif

    ret = xTaskCreate(led_task, "led_task", LED_TASK_STACK_WORDS, NULL, LED_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        printf("[致命错误] 创建 led_task 失败\r\n");
        for (;;) {
        }
    }

#if (M3_AUTO_DEMO_ENABLE != 0U) || (M3_VOFA_FIREWATER_MODE != 0U)
    ret = xTaskCreate(pump_m3_test_task, "pump_m3_test", PUMP_TEST_TASK_STACK_WORDS, NULL,
                      PUMP_TEST_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        printf("[致命错误] 创建 pump_m3_test_task 失败\r\n");
        for (;;) {
        }
    }
#endif

    vTaskStartScheduler();

    /* 正常情况下调度器不会返回 */
    for (;;) {
    }
}

