#include <stdio.h>

#include "sensor_tasks.h"

#include "control_task.h"   /* xSensorQueue / xHeartbeatGroup / HEARTBEAT_SENSOR 在这里 extern */
#include "sensors_act_if.h"

/*
 * [成员 C 负责] 周期性传感采集任务。
 * 第 1 步：创建传感任务骨架（空循环 + 心跳）。
 * 第 3 步：接入 5 路采样（温度/液位/TDS/漏水/浮球），构造传感事件投递全局 xSensorQueue。
 *
 * 采样周期 1000ms：DS18B20 温度转换约 750ms，用 "上一轮 read + 本轮 request" 流水线，1s 足够。
 */

static uint32_t s_sensor_dropped = 0;  /* 队列满导致的丢包计数 */

/* 投递一个传感事件到全局 xSensorQueue；队列满则丢包计数（非阻塞，不卡采样） */
static void post_event(const sensor_event_t *ev)
{
    if (xQueueSend(xSensorQueue, ev, 0) != pdPASS) {
        s_sensor_dropped++;
    }
}

static void sample_temperature(float *temp_c, bool *temp_valid)
{
    sensor_event_t ev;
    /* 读上一轮发起的转换结果；第一次循环还没发起过 → valid=false，状态机会忽略 */
    *temp_valid = (sensor_temp_read_c(temp_c) == APP_OK);
    ev.type = SENSOR_EVENT_TEMPERATURE;
    ev.valid = *temp_valid;
    ev.value.temperature_c = *temp_c;
    post_event(&ev);

    (void)sensor_temp_request();  /* 发起下一次转换，下个周期读 */
}

static void sample_level(float *level_cm, bool *valid)
{
    sensor_event_t ev;
    *valid = (sensor_level_read_cm(level_cm) == APP_OK);
    ev.type = SENSOR_EVENT_LEVEL;
    ev.valid = *valid;
    ev.value.level_cm = *level_cm;
    post_event(&ev);
}

static void sample_tds(float temp_c, float *tds_ppm, bool *valid)
{
    sensor_event_t ev;
    *valid = (sensor_tds_read_ppm(temp_c, tds_ppm) == APP_OK);
    ev.type = SENSOR_EVENT_TDS;
    ev.valid = *valid;
    ev.value.tds_ppm = *tds_ppm;
    post_event(&ev);
}

static void sample_leak(bool *leak)
{
    sensor_event_t ev;
    *leak = sensor_is_leaking();
    ev.type = SENSOR_EVENT_LEAK;
    ev.valid = true;              /* 布尔量读了就有值，无"无效"概念 */
    ev.value.leak = *leak;
    post_event(&ev);
}

static void sample_float_low(bool *float_low)
{
    sensor_event_t ev;
    *float_low = sensor_is_float_low();
    ev.type = SENSOR_EVENT_FLOAT_LOW;
    ev.valid = true;
    ev.value.float_low = *float_low;
    post_event(&ev);
}

static void sensor_task(void *pvParameters)
{
    (void)pvParameters;          /* 队列走全局 xSensorQueue，不需要参数 */
    TickType_t last_wake = xTaskGetTickCount();

    float temp_c = 0.0f, level_cm = 0.0f, tds_ppm = 0.0f;
    bool leak = false, float_low = false;
    bool temp_valid = false, level_valid = false, tds_valid = false;

    (void)sensor_temp_request();  /* 先发起第一次温度转换 */

    for (;;) {
        sample_temperature(&temp_c, &temp_valid);
        sample_level(&level_cm, &level_valid);
        sample_tds(temp_c, &tds_ppm, &tds_valid);
        sample_leak(&leak);
        sample_float_low(&float_low);

        /* 第 3 步验收：串口打印最新采样值 */
        printf("[SENSOR] T=%.1fC(%d) L=%.1fcm(%d) TDS=%.0fppm(%d) leak=%d low=%d drop=%lu\r\n",
               temp_c, (int)temp_valid, level_cm, (int)level_valid,
               tds_ppm, (int)tds_valid, (int)leak, (int)float_low,
               (unsigned long)s_sensor_dropped);

        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_SENSOR);
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000U));
    }
}

void sensor_tasks_init(void)
{
    BaseType_t ret = xTaskCreate(sensor_task, "sensor",
                                 SENSOR_TASK_STACK, NULL, SENSOR_TASK_PRIO,
                                 &xSensorTaskHandle);
    if (ret != pdPASS) {
        printf("[FATAL] create sensor_task failed\r\n");
    }
}
