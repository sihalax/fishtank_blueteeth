#include "sensor_tasks.h"

#include "sensors_act_if.h"

/*
 * [成员 C 负责] 传感任务默认桩实现，待阶段 3 创建温/液位/TDS/安全 IO 采样任务。
 */
void sensor_tasks_init(QueueHandle_t sensor_queue)
{
    (void)sensor_queue;
}
