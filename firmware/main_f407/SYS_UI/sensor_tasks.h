#ifndef SENSOR_TASKS_H
#define SENSOR_TASKS_H

#include "FreeRTOS.h"
#include "queue.h"

/*
 * [成员 C 负责] 周期性传感采集任务（使用 vTaskDelayUntil 保证严格采样周期并统计丢包数）。
 */
void sensor_tasks_init(QueueHandle_t sensor_queue);

#endif /* SENSOR_TASKS_H */
