#include <stdio.h>

#include "sensor_tasks.h"

#include "control_task.h"   /* xSensorQueue / xHeartbeatGroup / HEARTBEAT_SENSOR 在这里 extern */
#include "sensors_act_if.h"

/*
 * [成员 C/B 合流优化] 周期性传感采集任务（10 ms 内部节拍 + 1000 ms 常规上报）。
 *   1. 漏水/浮球每 10 ms 轮询一次，满足成员 B 的 5 次采样 50 ms 消抖与低水位秒停加热；
 *      消抖状态跳变时立即向状态机投递安全事件；
 *   2. DS18B20 (>=750 ms) 与 HC-SR04 (~60 ms) 非阻塞状态机等待期间返回 APP_ERR_INVALID_STATE
 *      仅表示“正在测量”，不误判为故障，真正超时/无探头/CRC 错才置 valid=false；
 *   3. TDS 温度补偿使用有效水温或回退 25.0 °C。
 */

#define SENSOR_POLL_MS          10U
#define SENSOR_REPORT_TICKS     100U   /* 100 * 10ms = 1000 ms 常规上报周期 */
#define TEMP_CONV_WAIT_MS       760U   /* DS18B20 12-bit 转换最短等待 750 ms */
#define TEMP_CONV_TIMEOUT_MS    1200U
#define LEVEL_STALE_TIMEOUT_MS  1500U
#define LEVEL_MAX_FAIL_CNT      3U
#define SAFETY_SETTLE_TICKS     6U     /* 上电后等待 60 ms 完成首轮 5 次消抖采样 */

static uint32_t s_sensor_dropped = 0;  /* 队列满导致的丢包计数 */

/* 投递一个传感事件到全局 xSensorQueue；队列满则丢包计数（非阻塞，不卡采样） */
static void post_event(const sensor_event_t *ev)
{
    if (xQueueSend(xSensorQueue, ev, 0) != pdPASS) {
        s_sensor_dropped++;
    }
}

static void post_temp_event(float temp_c, bool valid)
{
    sensor_event_t ev;
    ev.type                = SENSOR_EVENT_TEMPERATURE;
    ev.valid               = valid;
    ev.value.temperature_c = temp_c;
    post_event(&ev);
}

static void post_level_event(float level_cm, bool valid)
{
    sensor_event_t ev;
    ev.type           = SENSOR_EVENT_LEVEL;
    ev.valid          = valid;
    ev.value.level_cm = level_cm;
    post_event(&ev);
}

static void post_tds_event(float tds_ppm, bool valid)
{
    sensor_event_t ev;
    ev.type          = SENSOR_EVENT_TDS;
    ev.valid         = valid;
    ev.value.tds_ppm = tds_ppm;
    post_event(&ev);
}

static void post_leak_event(bool leak)
{
    sensor_event_t ev;
    ev.type       = SENSOR_EVENT_LEAK;
    ev.valid      = true;
    ev.value.leak = leak;
    post_event(&ev);
}

static void post_float_low_event(bool float_low)
{
    sensor_event_t ev;
    ev.type            = SENSOR_EVENT_FLOAT_LOW;
    ev.valid           = true;
    ev.value.float_low = float_low;
    post_event(&ev);
}

static void sensor_task(void *pvParameters)
{
    TickType_t last_wake       = xTaskGetTickCount();
    uint32_t   report_ticks    = 0U;
    uint32_t   boot_ticks      = 0U;

    float      temp_c          = 0.0f;
    float      level_cm        = 0.0f;
    float      tds_ppm         = 0.0f;
    bool       temp_valid      = false;
    bool       level_valid     = false;
    bool       tds_valid       = false;
    bool       leak            = false;
    bool       float_low       = true;
    bool       prev_leak       = false;
    bool       prev_float_low  = true;
    bool       safety_settled  = false;

    bool       temp_converting = false;
    uint16_t   temp_wait_ms    = 0U;
    uint16_t   temp_retry_ms   = 0U;

    uint16_t   level_age_ms    = 0U;
    uint8_t    level_fail_cnt  = 0U;

    (void)pvParameters;

    /* 启动首轮 DS18B20 温度转换，约 760 ms 后在第 1 次 1 s 上报前即可读出有效温度 */
    if (sensor_temp_request() == APP_OK) {
        temp_converting = true;
    }

    for (;;) {
        app_err_t err;
        float     raw_val;

        /* 1. 每 10 ms 采样漏水与浮球（完成 50 ms 消抖 + 低水位实时熄灭加热），跳变立刻上报 */
        leak      = sensor_is_leaking();
        float_low = sensor_is_float_low();

        if (!safety_settled) {
            boot_ticks++;
            if (boot_ticks >= SAFETY_SETTLE_TICKS) {
                safety_settled = true;
                prev_leak      = leak;
                prev_float_low = float_low;
                post_leak_event(leak);
                post_float_low_event(float_low);
            }
        } else {
            if (leak != prev_leak) {
                prev_leak = leak;
                post_leak_event(leak);
            }
            if (float_low != prev_float_low) {
                prev_float_low = float_low;
                post_float_low_event(float_low);
            }
        }

        /* 2. 非阻塞跟进 DS18B20 转换状态机 */
        if (temp_converting) {
            temp_wait_ms += SENSOR_POLL_MS;
            if (temp_wait_ms >= TEMP_CONV_WAIT_MS) {
                err = sensor_temp_read_c(&raw_val);
                if (err == APP_OK) {
                    temp_c          = raw_val;
                    temp_valid      = true;
                    temp_converting = false;
                    temp_wait_ms    = 0U;
                    temp_retry_ms   = 0U;
                    if (sensor_temp_request() == APP_OK) {
                        temp_converting = true;
                    }
                } else if (err == APP_ERR_INVALID_STATE) {
                    if (temp_wait_ms >= TEMP_CONV_TIMEOUT_MS) {
                        temp_valid      = false;
                        temp_converting = false;
                        temp_wait_ms    = 0U;
                    }
                } else {
                    temp_valid      = false;
                    temp_converting = false;
                    temp_wait_ms    = 0U;
                }
            }
        } else {
            temp_retry_ms += SENSOR_POLL_MS;
            if (temp_retry_ms >= 1000U) {
                temp_retry_ms = 0U;
                if (sensor_temp_request() == APP_OK) {
                    temp_converting = true;
                    temp_wait_ms    = 0U;
                } else {
                    temp_valid = false;
                }
            }
        }

        /* 3. 非阻塞跟进 HC-SR04 测距与 60 ms 触发节拍 */
        err = sensor_level_read_cm(&raw_val);
        if (err == APP_OK) {
            level_cm       = raw_val;
            level_valid    = true;
            level_fail_cnt = 0U;
            level_age_ms   = 0U;
        } else if (err == APP_ERR_INVALID_STATE) {
            if (level_age_ms < LEVEL_STALE_TIMEOUT_MS) {
                level_age_ms += SENSOR_POLL_MS;
            }
            if (level_age_ms >= LEVEL_STALE_TIMEOUT_MS) {
                level_valid = false;
            }
        } else {
            if (level_fail_cnt < LEVEL_MAX_FAIL_CNT) {
                level_fail_cnt++;
            }
            if (level_age_ms < LEVEL_STALE_TIMEOUT_MS) {
                level_age_ms += SENSOR_POLL_MS;
            }
            if ((level_fail_cnt >= LEVEL_MAX_FAIL_CNT) ||
                (level_age_ms >= LEVEL_STALE_TIMEOUT_MS)) {
                level_valid = false;
            }
        }

        /* 4. 每 1000 ms（100 拍）采样一次 TDS、统一投递五路快照事件、打印串口并打卡心跳 */
        report_ticks++;
        if (report_ticks >= SENSOR_REPORT_TICKS) {
            float tds_temp_comp = temp_valid ? temp_c : 25.0f;
            report_ticks = 0U;

            if (sensor_tds_read_ppm(tds_temp_comp, &raw_val) == APP_OK) {
                tds_ppm   = raw_val;
                tds_valid = true;
            } else {
                tds_valid = false;
            }

            post_temp_event(temp_c, temp_valid);
            post_level_event(level_cm, level_valid);
            post_tds_event(tds_ppm, tds_valid);
            post_leak_event(leak);
            post_float_low_event(float_low);

            printf("[SENSOR] T=%.1fC(%d) L=%.1fcm(%d) TDS=%.0fppm(%d) leak=%d low=%d drop=%lu\r\n",
                   (double)temp_c, (int)temp_valid,
                   (double)level_cm, (int)level_valid,
                   (double)tds_ppm, (int)tds_valid,
                   (int)leak, (int)float_low,
                   (unsigned long)s_sensor_dropped);

            xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_SENSOR);
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(SENSOR_POLL_MS));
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
