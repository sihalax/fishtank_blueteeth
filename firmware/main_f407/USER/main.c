#include <stdio.h>

#include "stm32f4xx.h"
#include "FreeRTOS.h"
#include "task.h"

#include "bsp_led.h"
#include "bsp_uart.h"

#define LED_TASK_STACK_WORDS  256U
#define LED_TASK_PRIORITY     1U

static void led_task(void *pvParameters)
{
    uint32_t loop_count = 0U;
    (void)pvParameters;

    for (;;) {
        bsp_led_toggle(BSP_LED_GREEN);
        loop_count++;
        if ((loop_count % 4U) == 0U) {
            UBaseType_t hwm = uxTaskGetStackHighWaterMark(NULL);
            printf("[LED] alive, stack high water mark = %u words\r\n", (unsigned int)hwm);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    printf("[FATAL] Stack overflow in task: %s\r\n", (pcTaskName != NULL) ? pcTaskName : "unknown");
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    printf("[FATAL] FreeRTOS malloc failed!\r\n");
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

    printf("FishTank boot, SystemCoreClock=%u\r\n", (unsigned int)SystemCoreClock);

    ret = xTaskCreate(led_task, "led_task", LED_TASK_STACK_WORDS, NULL, LED_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        printf("[FATAL] Failed to create led_task\r\n");
        for (;;) {
        }
    }

    vTaskStartScheduler();

    /* 正常情况下调度器不会返回 */
    for (;;) {
    }
}
