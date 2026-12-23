#include <stdio.h>
#include <string.h>

#include "cli_task.h"

#include "bsp_flow.h"
#include "bsp_rtc.h"
#include "bsp_uart.h"
#include "control_task.h"
#include "doser_local.h"
#include "motor_can_if.h"
#include "param_store.h"
#include "pump_pid.h"

/*
 * [成员 C 负责] USART1 串口命令行任务。
 * 第 1 步：创建 CLI 任务骨架（空循环 + 心跳）。
 * 第 4 步：从串口行队列取完整一行 → 解析 → 投 xCommandQueue。
 * 串口字节接收（中断/DMA）由 BSP 层负责，合流后通过回调注册把 cli_uart_line_cb 挂给 BSP。
 */

/*
 * 串口行接收回调：注册给 BSP 层，攒满一行后调用，将整行安全投递进 xUartLineQueue。
 * 自动区分中断/任务上下文，在 USART1 中断或 DMA+IDLE 中断里调用均安全。
 */
static void cli_uart_line_cb(const char *line)
{
    char buf[UART_LINE_MAX];
    if (xUartLineQueue == NULL || line == NULL) {
        return;
    }

    /* 先拷贝进定长缓冲区并强制补 '\0'，避免 xQueueSend 固定拷贝 UART_LINE_MAX 字节时越界读 */
    strncpy(buf, line, UART_LINE_MAX - 1U);
    buf[UART_LINE_MAX - 1U] = '\0';

    if (xPortIsInsideInterrupt() == pdTRUE) {
        BaseType_t woken = pdFALSE;
        (void)xQueueSendFromISR(xUartLineQueue, buf, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        (void)xQueueSend(xUartLineQueue, buf, 0);
    }
}

/* 投递命令到 xCommandQueue，队列满打印丢弃 */
static void post_command(const control_command_t *cmd)
{
    if (xQueueSend(xCommandQueue, cmd, 0) != pdPASS) {
        printf("[CLI] command queue full, dropped\r\n");
    }
}

static void cli_cmd_status(void)
{
    status_snapshot_t s;
    if (control_task_get_snapshot(&s) != APP_OK) {
        printf("[CLI] status unavailable\r\n");
        return;
    }
    printf("[STATUS] state=%s T=%.1fC L=%.1fcm TDS=%.0fppm leak=%d low=%d "
           "fill=%d drain=%d heat=%d dry=%d offline=%d feed=%u tout=%d lkl=%d\r\n",
           state_machine_state_to_string(s.state),
           s.temperature_c, s.level_cm, s.tds_ppm,
           (int)s.leak, (int)s.float_low,
           (int)s.fill_enabled, (int)s.drain_enabled, (int)s.heater_enabled,
           (int)s.pump_dry_run, (int)s.module_offline,
           (unsigned int)s.feeding_volume_tenth_ml,
           (int)s.operation_timed_out, (int)s.leak_latched);
}

static void cli_cmd_mode(const char *arg)
{
    control_command_t cmd;
    memset(&cmd, 0, sizeof(cmd));

    if (strcmp(arg, "manual") == 0) {
        cmd.type = CONTROL_COMMAND_SET_MANUAL_MODE;
        cmd.enabled = true;
        post_command(&cmd);
    } else if (strcmp(arg, "maint") == 0) {
        cmd.type = CONTROL_COMMAND_SET_MAINTENANCE_MODE;
        cmd.enabled = true;
        post_command(&cmd);
    } else if (strcmp(arg, "auto") == 0) {
        /* 退手动 or 退维护：读快照看当前在哪，发对应退出命令 */
        status_snapshot_t s;
        if (control_task_get_snapshot(&s) == APP_OK &&
            s.state == SYSTEM_STATE_MAINTENANCE) {
            cmd.type = CONTROL_COMMAND_SET_MAINTENANCE_MODE;
        } else {
            cmd.type = CONTROL_COMMAND_SET_MANUAL_MODE;
        }
        cmd.enabled = false;
        post_command(&cmd);
    } else {
        printf("[CLI] usage: mode auto|manual|maint\r\n");
    }
}

static void cli_cmd_pump(const char *arg)
{
    char which[8], action[8];
    control_command_t cmd;
    memset(&cmd, 0, sizeof(cmd));

    if (sscanf(arg, "%7s %7s", which, action) != 2) {
        printf("[CLI] usage: pump fill|drain on|off\r\n");
        return;
    }
    cmd.type = CONTROL_COMMAND_SET_PUMP_STATE;
    if (strcmp(which, "fill") == 0) {
        cmd.pump = MANUAL_PUMP_FILL;
    } else if (strcmp(which, "drain") == 0) {
        cmd.pump = MANUAL_PUMP_DRAIN;
    } else {
        printf("[CLI] usage: pump fill|drain on|off\r\n");
        return;
    }
    if (strcmp(action, "on") == 0) {
        cmd.enabled = true;
    } else if (strcmp(action, "off") == 0) {
        cmd.enabled = false;
    } else {
        printf("[CLI] usage: pump fill|drain on|off\r\n");
        return;
    }
    post_command(&cmd);
}

static void cli_cmd_feed(const char *arg)
{
    int ml = 0;
    control_command_t cmd;
    memset(&cmd, 0, sizeof(cmd));

    /* feed <ml>：毫升，转 0.1mL（×10）；与本地 PE5 蠕动泵物理上限 200 mL 对齐 */
    if (sscanf(arg, "%d", &ml) != 1 || ml <= 0 || ml > 200) {
        printf("[CLI] usage: feed <1~200>\r\n");
        return;
    }
    cmd.type = CONTROL_COMMAND_START_FEEDING;
    cmd.volume_tenth_ml = (uint16_t)(ml * 10);
    post_command(&cmd);
}

/* 循环泵/造浪物理范围（与成员 A 实测上限 1.0 L/min、干转线 0.3 L/min 对齐） */
#define WAVE_FLOW_MIN_LPM     0.4f
#define WAVE_FLOW_MAX_LPM     1.0f
#define WAVE_FLOW_EPS         0.001f
#define WAVE_PERIOD_MIN_MS    1000U
#define WAVE_PERIOD_MAX_MS    60000U
#define WAVE_DEFAULT_BASE_LPM 0.7f
#define WAVE_DEFAULT_AMP_LPM  0.3f
#define WAVE_DEFAULT_PERIOD   8000U

static void cli_cmd_wave(const char *arg)
{
    float    base = 0.0f;
    float    amp  = 0.0f;
    unsigned int period = 0U;
    app_err_t    err;

    /* 1. 停泵：wave off 或 wave 0 */
    if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0) {
        (void)control_task_set_circ_config(CIRC_PUMP_MODE_OFF, 0.0f, 0.0f, 0U);
        printf("[CLI] circ pump: OFF\r\n");
        return;
    }

    /* 2. 默认正弦造浪：wave on (0.7 ± 0.3 L/min, 8000ms) */
    if (strcmp(arg, "on") == 0) {
        err = control_task_set_circ_config(CIRC_PUMP_MODE_WAVE,
                                           WAVE_DEFAULT_BASE_LPM,
                                           WAVE_DEFAULT_AMP_LPM,
                                           WAVE_DEFAULT_PERIOD);
        if (err == APP_OK) {
            printf("[CLI] wave: ON base=%.2f amp=%.2f period=%ums\r\n",
                   (double)WAVE_DEFAULT_BASE_LPM, (double)WAVE_DEFAULT_AMP_LPM,
                   (unsigned int)WAVE_DEFAULT_PERIOD);
        } else {
            printf("[CLI] wave rejected (busy/fault state)\r\n");
        }
        return;
    }

    /* 3. 恒流模式：wave const <lpm> (0.4 ~ 1.0 L/min) */
    if (strncmp(arg, "const ", 6) == 0 && sscanf(arg + 6, "%f", &base) == 1) {
        if (base < (WAVE_FLOW_MIN_LPM - WAVE_FLOW_EPS) ||
            base > (WAVE_FLOW_MAX_LPM + WAVE_FLOW_EPS)) {
            printf("[CLI] const range: %.1f ~ %.1f L/min\r\n",
                   (double)WAVE_FLOW_MIN_LPM, (double)WAVE_FLOW_MAX_LPM);
            return;
        }
        err = control_task_set_circ_config(CIRC_PUMP_MODE_CONST, base, 0.0f, 0U);
        if (err == APP_OK) {
            printf("[CLI] circ pump: CONST %.2f L/min\r\n", (double)base);
        } else {
            printf("[CLI] wave rejected (busy/fault state)\r\n");
        }
        return;
    }

    /* 4. 自定义正弦造浪：wave <base> <amp> <period_ms> */
    if (sscanf(arg, "%f %f %u", &base, &amp, &period) == 3) {
        if (amp <= 0.0f ||
            (base - amp) < (WAVE_FLOW_MIN_LPM - WAVE_FLOW_EPS) ||
            (base + amp) > (WAVE_FLOW_MAX_LPM + WAVE_FLOW_EPS) ||
            period < WAVE_PERIOD_MIN_MS ||
            period > WAVE_PERIOD_MAX_MS) {
            printf("[CLI] wave limits: base-amp>=%.1f, base+amp<=%.1f, period %u~%ums\r\n",
                   (double)WAVE_FLOW_MIN_LPM, (double)WAVE_FLOW_MAX_LPM,
                   (unsigned int)WAVE_PERIOD_MIN_MS, (unsigned int)WAVE_PERIOD_MAX_MS);
            return;
        }
        err = control_task_set_circ_config(CIRC_PUMP_MODE_WAVE, base, amp, (uint32_t)period);
        if (err == APP_OK) {
            printf("[CLI] wave: base=%.2f amp=%.2f period=%ums\r\n",
                   (double)base, (double)amp, period);
        } else {
            printf("[CLI] wave rejected (busy/fault state)\r\n");
        }
        return;
    }

    printf("[CLI] usage: wave off | wave on | wave const <0.4~1.0> | wave <base> <amp> <ms>\r\n");
}

static void cli_cmd_ack(void)
{
    control_command_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = CONTROL_COMMAND_ACK_FAULT;
    post_command(&cmd);
}

static void cli_cmd_set(const char *arg)
{
    system_params_t   p;
    control_command_t cmd;
    float v1 = 0.0f, v2 = 0.0f, v3 = 0.0f;

    /* 先读出现有参数（若首次空片会自动填默认值） */
    (void)param_store_load(&p);

    if (strcmp(arg, "show") == 0) {
        printf("[PARAM] T=%.1f/%.1fC L=%.1f/%.1f/%.1fcm TDS=%.0fppm flow=%.2fL/m "
               "sched=1:%s(%02u:%02u,%umL) 2:%s(%02u:%02u,%umL) 3:%s(%02u:%02u,%umL)\r\n",
               (double)p.temp_low_c, (double)p.temp_target_c,
               (double)p.level_full_cm, (double)p.level_target_cm, (double)p.level_empty_cm,
               (double)p.tds_change_ppm, (double)p.circ_flow_lpm,
               p.sched[0].enabled ? "ON" : "OFF", (unsigned int)p.sched[0].hour,
               (unsigned int)p.sched[0].min, (unsigned int)p.sched[0].feed_ml,
               p.sched[1].enabled ? "ON" : "OFF", (unsigned int)p.sched[1].hour,
               (unsigned int)p.sched[1].min, (unsigned int)p.sched[1].feed_ml,
               p.sched[2].enabled ? "ON" : "OFF", (unsigned int)p.sched[2].hour,
               (unsigned int)p.sched[2].min, (unsigned int)p.sched[2].feed_ml);
        return;
    } else if (strncmp(arg, "tds ", 4) == 0 && sscanf(arg + 4, "%f", &v1) == 1) {
        p.tds_change_ppm = v1;
    } else if (strncmp(arg, "temp ", 5) == 0 && sscanf(arg + 5, "%f %f", &v1, &v2) == 2) {
        p.temp_low_c    = v1;
        p.temp_target_c = v2;
    } else if (strncmp(arg, "level ", 6) == 0 &&
               sscanf(arg + 6, "%f %f %f", &v1, &v2, &v3) == 3) {
        p.level_full_cm   = v1;
        p.level_target_cm = v2;
        p.level_empty_cm  = v3;
    } else if (strncmp(arg, "flow ", 5) == 0 && sscanf(arg + 5, "%f", &v1) == 1) {
        p.circ_flow_lpm = v1;
    } else {
        printf("[CLI] usage: set show | set tds <ppm> | set temp <low> <tgt> | "
               "set level <full> <tgt> <empty> | set flow <lpm>\r\n");
        return;
    }

    if (param_store_save(&p) == APP_OK) {
        /* 掉电保存成功后，通过命令队列热更新状态机阈值（无需重启即生效） */
        memset(&cmd, 0, sizeof(cmd));
        cmd.type                       = CONTROL_COMMAND_SET_THRESHOLDS;
        cmd.thresholds.level_full_cm   = p.level_full_cm;
        cmd.thresholds.level_target_cm = p.level_target_cm;
        cmd.thresholds.level_empty_cm  = p.level_empty_cm;
        cmd.thresholds.temp_low_c      = p.temp_low_c;
        cmd.thresholds.temp_target_c   = p.temp_target_c;
        cmd.thresholds.tds_high_ppm    = p.tds_change_ppm;
        post_command(&cmd);

        printf("[CLI] saved: T=%.1f/%.1fC L=%.1f/%.1f/%.1fcm TDS=%.0f flow=%.2f "
               "sched=1:%s(%02u:%02u,%umL) 2:%s(%02u:%02u,%umL) 3:%s(%02u:%02u,%umL)\r\n",
               (double)p.temp_low_c, (double)p.temp_target_c,
               (double)p.level_full_cm, (double)p.level_target_cm, (double)p.level_empty_cm,
               (double)p.tds_change_ppm, (double)p.circ_flow_lpm,
               p.sched[0].enabled ? "ON" : "OFF", (unsigned int)p.sched[0].hour,
               (unsigned int)p.sched[0].min, (unsigned int)p.sched[0].feed_ml,
               p.sched[1].enabled ? "ON" : "OFF", (unsigned int)p.sched[1].hour,
               (unsigned int)p.sched[1].min, (unsigned int)p.sched[1].feed_ml,
               p.sched[2].enabled ? "ON" : "OFF", (unsigned int)p.sched[2].hour,
               (unsigned int)p.sched[2].min, (unsigned int)p.sched[2].feed_ml);
    } else {
        printf("[CLI] save failed (range invalid or EEPROM error)\r\n");
    }
}

static void cli_cmd_dose(const char *arg)
{
    doser_local_status_t ds;
    app_err_t            err;

    if (strcmp(arg, "prime") == 0) {
        err = doser_local_start_timed_ms(5000U);
        if (err != APP_OK) {
            printf("[DOSER] dose prime rejected: %s\r\n", app_err_to_str(err));
        }
    } else if (strcmp(arg, "cal") == 0) {
        err = doser_local_start_timed_ms(15000U);
        if (err != APP_OK) {
            printf("[DOSER] dose cal rejected: %s\r\n", app_err_to_str(err));
        }
    } else if (strcmp(arg, "stop") == 0) {
        doser_local_stop_normal();
        printf("[DOSER] stopped\r\n");
    } else if (strcmp(arg, "status") == 0) {
        doser_local_get_status(&ds);
        printf("[DOSER] state=%u pct=%u%% dosed=%.1f/%.1f mL pwm=%u%% fault=%u\r\n",
               (unsigned int)ds.state,
               (unsigned int)ds.progress_pct,
               (double)ds.dosed_tenth_ml * 0.1,
               (double)ds.target_tenth_ml * 0.1,
               (unsigned int)(ds.pwm_permille / 10U),
               (unsigned int)ds.fault_code);
    } else {
        printf("[CLI] usage: dose prime | dose cal | dose stop | dose status\r\n");
    }
}

static void cli_cmd_flow(void)
{
    bsp_flow_diag_t fd;

    bsp_flow_get_diag(&fd);
    printf("[FLOW] filt=%.2f raw=%.2f L/m pwm=%u mode=%u pb7=%u chatter=%u "
           "edges=%lu short=%lu valid=%lu raw_dt=%luus acc_dt=%luus\r\n",
           (double)bsp_flow_get_filtered_lpm(),
           (double)bsp_flow_get_raw_lpm(),
           (unsigned int)circ_pump_get_pwm_permille(),
           (unsigned int)pump_pid_get_mode(),
           (unsigned int)fd.pin_level, (unsigned int)fd.in_chatter,
           (unsigned long)fd.raw_edges, (unsigned long)fd.short_edges,
           (unsigned long)fd.valid_pulses, (unsigned long)fd.last_raw_us,
           (unsigned long)fd.last_acc_us);
}

static void cli_cmd_time(const char *arg)
{
    uint8_t      h = 0U, m = 0U, s = 0U;
    unsigned int ih = 0U, im = 0U, is = 0U;

    if (arg == NULL || arg[0] == '\0') {
        bsp_rtc_get_time(&h, &m, &s);
        printf("[RTC] %02u:%02u:%02u\r\n", (unsigned int)h, (unsigned int)m, (unsigned int)s);
        return;
    }

    if (strncmp(arg, "set ", 4) == 0 &&
        sscanf(arg + 4, "%u:%u:%u", &ih, &im, &is) == 3 &&
        ih <= 23U && im <= 59U && is <= 59U) {
        if (bsp_rtc_set_time((uint8_t)ih, (uint8_t)im, (uint8_t)is)) {
            printf("[RTC] set %02u:%02u:%02u\r\n", ih, im, is);
        } else {
            printf("[RTC] set failed\r\n");
        }
        return;
    }

    printf("[CLI] usage: time | time set HH:MM:SS\r\n");
}

static void cli_cmd_sched(const char *arg)
{
    system_params_t p;
    unsigned int    id = 0U, ih = 0U, im = 0U, ml = 0U;
    uint8_t         i;

    (void)param_store_load(&p);

    if (strcmp(arg, "on") == 0) {
        for (i = 0U; i < FEED_SCHED_SLOTS; i++) {
            p.sched[i].enabled = 1U;
        }
    } else if (strcmp(arg, "off") == 0) {
        for (i = 0U; i < FEED_SCHED_SLOTS; i++) {
            p.sched[i].enabled = 0U;
        }
    } else if (strncmp(arg, "on ", 3) == 0 && sscanf(arg + 3, "%u", &id) == 1 &&
               id >= 1U && id <= FEED_SCHED_SLOTS) {
        p.sched[id - 1U].enabled = 1U;
    } else if (strncmp(arg, "off ", 4) == 0 && sscanf(arg + 4, "%u", &id) == 1 &&
               id >= 1U && id <= FEED_SCHED_SLOTS) {
        p.sched[id - 1U].enabled = 0U;
    } else if (strncmp(arg, "set ", 4) == 0 &&
               sscanf(arg + 4, "%u %u:%u %u", &id, &ih, &im, &ml) == 4 &&
               id >= 1U && id <= FEED_SCHED_SLOTS &&
               ih <= 23U && im <= 59U && ml >= 1U && ml <= 200U) {
        p.sched[id - 1U].enabled = 1U;
        p.sched[id - 1U].hour    = (uint8_t)ih;
        p.sched[id - 1U].min     = (uint8_t)im;
        p.sched[id - 1U].feed_ml = (uint8_t)ml;
    } else if (strncmp(arg, "set ", 4) == 0 &&
               sscanf(arg + 4, "%u:%u %u", &ih, &im, &ml) == 3 &&
               ih <= 23U && im <= 59U && ml >= 1U && ml <= 200U) {
        /* 兼容旧写法：省略编号时默认修改第 1 组 */
        p.sched[0].enabled = 1U;
        p.sched[0].hour    = (uint8_t)ih;
        p.sched[0].min     = (uint8_t)im;
        p.sched[0].feed_ml = (uint8_t)ml;
    } else {
        printf("[CLI] usage: sched on [1~3] | sched off [1~3] | sched set [1~3] HH:MM <1~200>\r\n");
        return;
    }

    if (param_store_save(&p) == APP_OK) {
        for (i = 0U; i < FEED_SCHED_SLOTS; i++) {
            (void)control_task_set_schedule(i, p.sched[i].enabled != 0U,
                                            p.sched[i].hour, p.sched[i].min,
                                            p.sched[i].feed_ml);
        }
        printf("[SCHED] 1:%s(%02u:%02u,%umL) 2:%s(%02u:%02u,%umL) 3:%s(%02u:%02u,%umL)\r\n",
               p.sched[0].enabled ? "ON" : "OFF", (unsigned int)p.sched[0].hour,
               (unsigned int)p.sched[0].min, (unsigned int)p.sched[0].feed_ml,
               p.sched[1].enabled ? "ON" : "OFF", (unsigned int)p.sched[1].hour,
               (unsigned int)p.sched[1].min, (unsigned int)p.sched[1].feed_ml,
               p.sched[2].enabled ? "ON" : "OFF", (unsigned int)p.sched[2].hour,
               (unsigned int)p.sched[2].min, (unsigned int)p.sched[2].feed_ml);
    } else {
        printf("[SCHED] save failed\r\n");
    }
}

static void cli_process_line(const char *line)
{
    if (strcmp(line, "status") == 0) {
        cli_cmd_status();
    } else if (strcmp(line, "flow") == 0) {
        cli_cmd_flow();
    } else if (strcmp(line, "time") == 0) {
        cli_cmd_time(NULL);
    } else if (strncmp(line, "time ", 5) == 0) {
        cli_cmd_time(line + 5);
    } else if (strncmp(line, "sched ", 6) == 0) {
        cli_cmd_sched(line + 6);
    } else if (strncmp(line, "mode ", 5) == 0) {
        cli_cmd_mode(line + 5);
    } else if (strncmp(line, "pump ", 5) == 0) {
        cli_cmd_pump(line + 5);
    } else if (strncmp(line, "feed ", 5) == 0) {
        cli_cmd_feed(line + 5);
    } else if (strncmp(line, "dose ", 5) == 0) {
        cli_cmd_dose(line + 5);
    } else if (strncmp(line, "wave ", 5) == 0) {
        cli_cmd_wave(line + 5);
    } else if (strcmp(line, "ack") == 0) {
        cli_cmd_ack();
    } else if (strncmp(line, "set ", 4) == 0) {
        cli_cmd_set(line + 4);
    } else {
        printf("[CLI] unknown: %s\r\n", line);
    }
}

static void cli_task(void *pvParameters)
{
    (void)pvParameters;
    char line[UART_LINE_MAX];

    for (;;) {
        /* 阻塞等串口一行（BSP 中断/DMA 攒好后投进队列），最多 500ms；
           超时就打心跳，有数据就解析 */
        if (xQueueReceive(xUartLineQueue, line, pdMS_TO_TICKS(500U)) == pdPASS) {
            cli_process_line(line);
        }
        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_CLI);
    }
}

void cli_task_init(void)
{
    /* 注册串口行接收回调到 BSP 层（USB CH340 与蓝牙透传模块均可直接触发） */
    bsp_uart_set_line_callback(cli_uart_line_cb);

    BaseType_t ret = xTaskCreate(cli_task, "cli",
                                 CLI_TASK_STACK, NULL, CLI_TASK_PRIO,
                                 &xCliTaskHandle);
    if (ret != pdPASS) {
        printf("[FATAL] create cli_task failed\r\n");
    }
}

