#include <stdio.h>
#include <string.h>

#include "control_task.h"

#include "bsp_rtc.h"
#include "cli_task.h"
#include "diag_task.h"
#include "motor_can_if.h"
#include "param_store.h"
#include "sensor_tasks.h"
#include "sensors_act_if.h"
#include "ui_lcd_task.h"
#include "core/state_machine.h"

/*
 * [成员 C 负责] 核心控制任务与系统应用总入口。
 * 第 1 步：创建队列/事件组/互斥量与 5 个常驻任务骨架（空循环 + 心跳）。
 * 第 2 步：control_task 对接状态机——消费三队列驱动状态机，发布互斥锁保护的状态快照。
 */

/* 共享句柄定义 */
QueueHandle_t      xSensorQueue    = NULL;
QueueHandle_t      xCommandQueue   = NULL;
QueueHandle_t      xAsyncQueue     = NULL;
QueueHandle_t      xUartLineQueue  = NULL;
EventGroupHandle_t xHeartbeatGroup = NULL;
SemaphoreHandle_t  xStatusMutex    = NULL;

/* 5 个常驻任务句柄定义 */
TaskHandle_t xControlTaskHandle = NULL;
TaskHandle_t xSensorTaskHandle  = NULL;
TaskHandle_t xCliTaskHandle     = NULL;
TaskHandle_t xDiagTaskHandle    = NULL;
TaskHandle_t xLcdTaskHandle     = NULL;

/* 循环泵期望配置（默认恒流由 EEPROM 加载，CLI wave 更新，喂食结束后自动恢复） */
typedef struct {
    circ_pump_mode_t mode;
    float            base_lpm;
    float            amp_lpm;
    uint32_t         period_ms;
} circ_pump_cfg_t;

static circ_pump_cfg_t g_circ_cfg = {
    .mode      = CIRC_PUMP_MODE_CONST,
    .base_lpm  = 0.7f,
    .amp_lpm   = 0.3f,
    .period_ms = 8000U
};

/* 每日定时投喂配置（最多 3 组，由 EEPROM 加载，CLI sched 热更新） */
static feed_sched_slot_t g_sched[FEED_SCHED_SLOTS] = {
    { 1U,  8U, 0U, 10U },
    { 0U, 12U, 0U, 10U },
    { 0U, 18U, 0U, 10U }
};
static int16_t s_last_fed_hm = -1; /* 当天已触发的分钟序号，防同一分钟重复投喂 */

/* 状态机实例与对外快照（快照由 xStatusMutex 保护） */
static state_machine_t   g_machine;
static status_snapshot_t g_snapshot;

/* 状态机端口：执行器输出走成员 B 接口，时钟走 FreeRTOS 系统 tick */
static uint32_t now_ms(void)
{
    /* portTICK_PERIOD_MS = 1000 / configTICK_RATE_HZ，本项目 configTICK_RATE_HZ=1000，即 1 tick = 1ms */
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static const state_machine_port_t g_port = {
    .set_pump   = actuator_set_pump,   /* 状态机开/关泵 → 成员 B 执行器 */
    .set_heater = actuator_set_heater, /* 状态机开/关加热 → 成员 B 执行器 */
    .now_ms     = now_ms               /* 状态机读时间 → FreeRTOS 系统 tick */
};

/* ---- 队列消费：把队列里积压的事件全部喂给状态机 ---- */

static void drain_sensor_queue(void)
{
    sensor_event_t ev;
    /* 第 3 个参数 0 = 非阻塞：队列空了立刻返回，不在这傻等 */
    while (xQueueReceive(xSensorQueue, &ev, 0) == pdPASS) {
        (void)state_machine_process_sensor_event(&g_machine, &ev);
    }
}

static void drain_command_queue(void)
{
    control_command_t cmd;
    /* 0 = 非阻塞，同上 */
    while (xQueueReceive(xCommandQueue, &cmd, 0) == pdPASS) {
        (void)state_machine_process_command(&g_machine, &cmd);
    }
}

static void drain_async_queue(void)
{
    sys_async_event_t ev;
    /* 0 = 非阻塞，同上 */
    while (xQueueReceive(xAsyncQueue, &ev, 0) == pdPASS) {
        (void)state_machine_process_async_event(&g_machine, ev);
    }
}

/* ---- 快照发布：加锁拷贝状态机关键字段，供 LCD/CLI 读取 ---- */

static void publish_snapshot(uint8_t rtc_h, uint8_t rtc_m, uint8_t rtc_s)
{
    /* 等锁最多 10ms：拿不到说明 LCD/CLI 正在读，这个周期先跳过，下个周期再发布 */
    if (xSemaphoreTake(xStatusMutex, pdMS_TO_TICKS(10U)) != pdPASS) {
        return;
    }

    g_snapshot.state                   = g_machine.state;
    g_snapshot.temperature_c           = g_machine.temperature_c;
    g_snapshot.level_cm                = g_machine.level_cm;
    g_snapshot.tds_ppm                 = g_machine.tds_ppm;
    g_snapshot.tds_high_ppm            = g_machine.thresholds.tds_high_ppm;
    g_snapshot.leak                    = g_machine.leak;
    g_snapshot.leak_latched            = g_machine.leak_latched;
    g_snapshot.float_low               = g_machine.float_low;
    g_snapshot.fill_enabled            = g_machine.fill_enabled;
    g_snapshot.drain_enabled           = g_machine.drain_enabled;
    g_snapshot.heater_enabled          = g_machine.heater_enabled;
    g_snapshot.pump_dry_run            = g_machine.pump_dry_run;
    g_snapshot.module_offline          = g_machine.module_offline;
    g_snapshot.operation_timed_out     = g_machine.operation_timed_out;
    g_snapshot.water_change_phase      = g_machine.water_change_phase;
    g_snapshot.feeding_volume_tenth_ml = g_machine.feeding_volume_tenth_ml;
    g_snapshot.rtc_hour                = rtc_h;
    g_snapshot.rtc_min                 = rtc_m;
    g_snapshot.rtc_sec                 = rtc_s;
    memcpy(g_snapshot.sched, g_sched, sizeof(g_snapshot.sched));

    xSemaphoreGive(xStatusMutex);
}

app_err_t control_task_get_snapshot(status_snapshot_t *out)
{
    if (out == NULL || xStatusMutex == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    /* 等锁最多 10ms：拿不到说明控制任务正在写快照，这次读取失败 */
    if (xSemaphoreTake(xStatusMutex, pdMS_TO_TICKS(10U)) != pdPASS) {
        return APP_FAIL;
    }
    *out = g_snapshot;
    xSemaphoreGive(xStatusMutex);
    return APP_OK;
}

/* 将期望配置下发给成员 A 的循环泵 PID 模块 */
static void apply_circ_pump_config(const circ_pump_cfg_t *cfg)
{
    if (cfg->mode == CIRC_PUMP_MODE_WAVE) {
        circ_pump_set_wave_params(cfg->base_lpm, cfg->amp_lpm, cfg->period_ms);
        circ_pump_set_mode(CIRC_PUMP_MODE_WAVE, cfg->base_lpm);
    } else if (cfg->mode == CIRC_PUMP_MODE_CONST) {
        circ_pump_set_mode(CIRC_PUMP_MODE_CONST, cfg->base_lpm);
    } else {
        circ_pump_set_mode(CIRC_PUMP_MODE_OFF, 0.0f);
    }
}

app_err_t control_task_set_circ_config(circ_pump_mode_t mode,
                                       float base_lpm,
                                       float amp_lpm,
                                       uint32_t period_ms)
{
    status_snapshot_t s;
    circ_pump_cfg_t   cfg;

    /* 处于故障/维护/喂食态时禁止通过 CLI 强行开启循环泵（停泵始终允许） */
    if (mode != CIRC_PUMP_MODE_OFF) {
        if (control_task_get_snapshot(&s) != APP_OK) {
            return APP_FAIL;
        }
        if (s.state == SYSTEM_STATE_ERROR ||
            s.state == SYSTEM_STATE_MAINTENANCE ||
            s.state == SYSTEM_STATE_FEEDING) {
            return APP_ERR_INVALID_STATE;
        }
    }

    cfg.mode      = mode;
    cfg.base_lpm  = base_lpm;
    cfg.amp_lpm   = amp_lpm;
    cfg.period_ms = period_ms;

    if (xStatusMutex != NULL &&
        xSemaphoreTake(xStatusMutex, pdMS_TO_TICKS(10U)) == pdPASS) {
        g_circ_cfg = cfg;
        xSemaphoreGive(xStatusMutex);
    } else {
        g_circ_cfg = cfg;
    }

    apply_circ_pump_config(&cfg);
    return APP_OK;
}

app_err_t control_task_set_schedule(uint8_t slot,
                                    bool enabled,
                                    uint8_t hour,
                                    uint8_t min,
                                    uint8_t feed_ml)
{
    if (slot >= FEED_SCHED_SLOTS || hour > 23U || min > 59U || feed_ml < 1U || feed_ml > 200U) {
        return APP_ERR_INVALID_ARG;
    }

    if (xStatusMutex != NULL &&
        xSemaphoreTake(xStatusMutex, pdMS_TO_TICKS(10U)) == pdPASS) {
        g_sched[slot].enabled = enabled ? 1U : 0U;
        g_sched[slot].hour    = hour;
        g_sched[slot].min     = min;
        g_sched[slot].feed_ml = feed_ml;
        s_last_fed_hm         = -1; /* 修改计划后重置同分钟防重标志 */
        xSemaphoreGive(xStatusMutex);
    } else {
        g_sched[slot].enabled = enabled ? 1U : 0U;
        g_sched[slot].hour    = hour;
        g_sched[slot].min     = min;
        g_sched[slot].feed_ml = feed_ml;
        s_last_fed_hm         = -1;
    }
    return APP_OK;
}

/* 检查每日定时投喂（3 组槽位）：任意槽位到点（HH:MM:00）且处于 IDLE 时触发定量喂食 */
static void check_scheduled_feeding(uint8_t h, uint8_t m, uint8_t s)
{
    int16_t cur_hm = (int16_t)((uint16_t)h * 60U + (uint16_t)m);
    uint8_t i;

    if (s_last_fed_hm != -1 && s_last_fed_hm != cur_hm) {
        s_last_fed_hm = -1;
    }

    if (s != 0U || s_last_fed_hm == cur_hm || g_machine.state != SYSTEM_STATE_IDLE) {
        return;
    }

    for (i = 0U; i < FEED_SCHED_SLOTS; i++) {
        if (g_sched[i].enabled != 0U && h == g_sched[i].hour && m == g_sched[i].min) {
            control_command_t cmd;
            memset(&cmd, 0, sizeof(cmd));
            cmd.type            = CONTROL_COMMAND_START_FEEDING;
            cmd.volume_tenth_ml = (uint16_t)((uint16_t)g_sched[i].feed_ml * 10U);

            if (state_machine_process_command(&g_machine, &cmd) == APP_OK) {
                s_last_fed_hm = cur_hm;
                printf("[SCHED] #%u trigger feed %umL at %02u:%02u:%02u\r\n",
                       (unsigned int)(i + 1U),
                       (unsigned int)g_sched[i].feed_ml,
                       (unsigned int)h, (unsigned int)m, (unsigned int)s);
            }
            break;
        }
    }
}

/* 需暂停循环泵的状态集合：喂食（防冲散饲料）、维护、故障 */
static bool is_circ_paused_state(system_state_t st)
{
    return (st == SYSTEM_STATE_FEEDING ||
            st == SYSTEM_STATE_MAINTENANCE ||
            st == SYSTEM_STATE_ERROR);
}

/* 加锁读取期望配置并恢复循环泵输出（若用户设为 OFF 则保持停机） */
static void restore_circ_pump_config(void)
{
    circ_pump_cfg_t cfg;

    if (xStatusMutex != NULL &&
        xSemaphoreTake(xStatusMutex, pdMS_TO_TICKS(10U)) == pdPASS) {
        cfg = g_circ_cfg;
        xSemaphoreGive(xStatusMutex);
    } else {
        cfg = g_circ_cfg;
    }

    apply_circ_pump_config(&cfg);
}

/* ---- 状态切换边沿联动：只在状态变化时执行一次外部动作 ---- */

static void handle_state_transition(system_state_t prev, system_state_t cur, bool *circ_started)
{
    if (prev == cur) {
        return;
    }

    /* 1. 刚离开 FEEDING 且非正常回 IDLE：保险停止蠕动泵 */
    if (prev == SYSTEM_STATE_FEEDING && cur != SYSTEM_STATE_IDLE) {
        (void)can_master_stop_dosing();
    }

    /* 2. 刚进入 FEEDING：暂停循环泵防冲散饲料，再启动定量投加 */
    if (cur == SYSTEM_STATE_FEEDING) {
        circ_pump_set_mode(CIRC_PUMP_MODE_OFF, 0.0f);
        if (can_master_start_dosing(g_machine.feeding_volume_tenth_ml) != APP_OK) {
            printf("[CTRL] start dosing failed\r\n");
            (void)state_machine_process_async_event(&g_machine, ASYNC_EVENT_DOSE_FAULT);
            return;
        }
        return;
    }

    /* 3. 刚进入 ERROR 或 MAINTENANCE：安全兜底，停掉循环泵（保留 g_circ_cfg） */
    if (is_circ_paused_state(cur)) {
        circ_pump_set_mode(CIRC_PUMP_MODE_OFF, 0.0f);
        return;
    }

    /* 4. 从暂停区（FEEDING/MAINTENANCE/ERROR）切回运行区：自动按记忆配置恢复循环泵 */
    if (is_circ_paused_state(prev) && !g_machine.pump_dry_run) {
        restore_circ_pump_config();
        if (circ_started != NULL) {
            *circ_started = true;
        }
    }
}

/* 干转警报自动消除参数：有效流量持续 500ms（5 个 100ms 周期）自动清零 */
#define DRY_RUN_CLEAR_FLOW_LPM   0.3f
#define DRY_RUN_CLEAR_HOLD_TICKS 5U

/* ---- 核心控制任务：100ms 一个周期 ---- */

static void control_task(void *pvParameters)
{
    (void)pvParameters;
    TickType_t     last_wake         = xTaskGetTickCount(); /* 记下"上次醒来"的时刻 */
    system_state_t prev_state        = g_machine.state;     /* 记住上一周期的状态，用于边沿检测 */
    uint8_t        flow_ok_ticks     = 0U;                  /* 检测到有效流量的连续周期计数 */
    bool           circ_boot_started = false;               /* 上电首次进入正常态自动启动标志 */

    for (;;) {
        uint8_t rtc_h = 0U, rtc_m = 0U, rtc_s = 0U;

        drain_sensor_queue();
        drain_command_queue();
        drain_async_queue();

        /* 检测到有效流量持续 500ms 后自动消除干转警报 */
        if (g_machine.pump_dry_run) {
            if (circ_pump_get_flow_lpm() >= DRY_RUN_CLEAR_FLOW_LPM) {
                flow_ok_ticks++;
                if (flow_ok_ticks >= DRY_RUN_CLEAR_HOLD_TICKS) {
                    flow_ok_ticks = 0U;
                    (void)state_machine_clear_pump_dry_run(&g_machine);
                    printf("[CTRL] flow detected, dry-run alarm cleared\r\n");
                }
            } else {
                flow_ok_ticks = 0U;
            }
        } else {
            flow_ok_ticks = 0U;
        }

        (void)state_machine_check_operation_timeout(&g_machine, now_ms());

        /* 读取 RTC 并检查是否到达每日定时投喂时刻 */
        bsp_rtc_get_time(&rtc_h, &rtc_m, &rtc_s);
        check_scheduled_feeding(rtc_h, rtc_m, rtc_s);

        /* 状态若发生变化，执行外部联动（停/恢复循环泵、启停本地蠕动泵） */
        handle_state_transition(prev_state, g_machine.state, &circ_boot_started);
        prev_state = g_machine.state;

        /* 上电首次进入安全运行态（关键传感器有效且无干转）：按记忆配置自动启动循环泵 */
        if (!circ_boot_started &&
            !is_circ_paused_state(g_machine.state) &&
            g_machine.level_valid && g_machine.temperature_valid &&
            !g_machine.pump_dry_run) {
            circ_boot_started = true;
            restore_circ_pump_config();
        }

        publish_snapshot(rtc_h, rtc_m, rtc_s);

        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_CONTROL);
        /* 100ms = 控制周期：每 100 毫秒把上面整套流程跑一遍（用 vTaskDelayUntil 保证节奏不漂移） */
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(100U));
    }
}

void control_task_init(void)
{
    system_params_t            p;
    state_machine_thresholds_t th;

    /* 先初始化状态机（内部会先把泵/加热全部关掉，保证上电安全），再加载 EEPROM 阈值 */
    (void)state_machine_init(&g_machine, &g_port);
    (void)param_store_load(&p);
    th.level_full_cm   = p.level_full_cm;
    th.level_target_cm = p.level_target_cm;
    th.level_empty_cm  = p.level_empty_cm;
    th.temp_low_c      = p.temp_low_c;
    th.temp_target_c   = p.temp_target_c;
    th.tds_high_ppm    = p.tds_change_ppm;
    (void)state_machine_set_thresholds(&g_machine, &th);
    g_circ_cfg.base_lpm = p.circ_flow_lpm;
    memcpy(g_sched, p.sched, sizeof(g_sched));

    BaseType_t ret = xTaskCreate(control_task, "control",
                                 CONTROL_TASK_STACK, NULL, CONTROL_TASK_PRIO,
                                 &xControlTaskHandle);
    if (ret != pdPASS) {
        printf("[FATAL] create control_task failed\r\n");
    }
}

app_err_t sys_post_async_event(sys_async_event_t event)
{
    if (xAsyncQueue == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    /* 0 = 非阻塞：队列满了立刻返回失败，不阻塞调用方（成员 A 的 ISR/任务） */
    if (xQueueSend(xAsyncQueue, &event, 0) != pdPASS) {
        return APP_FAIL;   /* 队列满，投递失败 */
    }
    return APP_OK;
}

/* ==== 一次性系统启动任务（独立于 control_task，初始化完成后自毁释放栈） ==== */

static void app_init_task(void *pvParameters)
{
    (void)pvParameters;

    /* 1. 初始化各子系统驱动与参数存储（此时调度器已运行，可安全使用 vTaskDelay） */
    bsp_rtc_init();
    param_store_init();
    sensors_act_init();
    motor_can_init();

    /* 2. 创建全部共享通信对象：4 队列 + 心跳事件组 + 快照互斥锁 */
    xSensorQueue    = xQueueCreate(SENSOR_QUEUE_LEN, sizeof(sensor_event_t));
    xCommandQueue   = xQueueCreate(COMMAND_QUEUE_LEN, sizeof(control_command_t));
    xAsyncQueue     = xQueueCreate(ASYNC_QUEUE_LEN, sizeof(sys_async_event_t));
    xUartLineQueue  = xQueueCreate(UART_LINE_QUEUE_LEN, UART_LINE_MAX);
    xHeartbeatGroup = xEventGroupCreate();      /* 心跳打卡板 */
    xStatusMutex    = xSemaphoreCreateMutex();  /* 快照锁 */

    if (xSensorQueue == NULL || xCommandQueue == NULL || xAsyncQueue == NULL ||
        xUartLineQueue == NULL || xHeartbeatGroup == NULL || xStatusMutex == NULL) {
        printf("[FATAL] create IPC objects failed\r\n");
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000U));
        }
    }

    /* 3. 创建 5 个常驻业务任务（本任务优先级最高，建完前不会被抢占，消除竞态） */
    control_task_init();
    sensor_tasks_init();
    diag_task_init();
    cli_task_init();
    ui_lcd_task_init();

    printf("[INIT] tasks started\r\n");

    /* 4. 一次性使命完成，删除自身并由空闲任务回收栈内存 */
    vTaskDelete(NULL);
}

void sys_ui_start(void)
{
    BaseType_t ret = xTaskCreate(app_init_task, "app_init",
                                 INIT_TASK_STACK, NULL, INIT_TASK_PRIO, NULL);
    if (ret != pdPASS) {
        printf("[FATAL] create app_init_task failed\r\n");
    }
}
