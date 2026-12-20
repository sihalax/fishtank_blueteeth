#ifndef SENSOR_TASKS_H
#define SENSOR_TASKS_H

#include "FreeRTOS.h"
#include "queue.h"

/*
 * [成员 C 负责] 周期性传感采集任务（使用 vTaskDelayUntil 保证严格采样周期并统计丢包数）。
 * 采样 5 路（温度/液位/TDS/漏水/浮球），事件投递全局 xSensorQueue（在 control_task.h extern）。
 */
void sensor_tasks_init(void);

#endif /* SENSOR_TASKS_H */
