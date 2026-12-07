#include "core/state_machine.h"

#include <math.h>
#include <stddef.h>

#include "core/app_log.h"

/*
 * 鱼缸核心控制有限状态机实现（参考 GustavoPellanda/IOT_Fish_Tank 独立重写）。
 * 改造点：
 *   1. 脱离平台 SDK，通过 state_machine_port_t 注入执行器与时钟；
 *   2. 时间单位由 64 位微秒改为 32 位毫秒，使用无符号减法避免 49.7 天回绕失效；
 *   3. 新增 CONTROL_COMMAND_ACK_FAULT 故障确认命令，解决超时锁存只能重启的问题。
 */

#define LEVEL_EMPTY_DISTANCE_CM   25.0f   /* 空缸液位距离阈值（越大水越少） */
#define LEVEL_FULL_DISTANCE_CM    8.0f    /* 满缸液位距离阈值（越小水越多） */
#define LEVEL_TARGET_DISTANCE_CM  14.0f   /* 自动补水/排水的目标距离 */
#define TEMPERATURE_LOW_C         24.0f   /* 触发加热的低温阈值 */
#define TEMPERATURE_TARGET_C      26.0f   /* 停止加热的目标温度阈值 */

#define FILLING_TIMEOUT_MS        300000U   /* 补水最长允许 5 分钟 */
#define DRAINING_TIMEOUT_MS       300000U   /* 排水最长允许 5 分钟 */
#define HEATING_TIMEOUT_MS        3600000U  /* 加热最长允许 60 分钟 */

const char *state_machine_state_to_string(system_state_t state)
{
    switch (state) {
        case SYSTEM_STATE_IDLE:
            return "IDLE";
        case SYSTEM_STATE_FILLING:
            return "FILLING";
        case SYSTEM_STATE_DRAINING:
            return "DRAINING";
        case SYSTEM_STATE_HEATING:
            return "HEATING";
        case SYSTEM_STATE_MANUAL:
            return "MANUAL";
        case SYSTEM_STATE_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}

/* 切换系统状态；进入受超时监督的状态时记录起始毫秒时间戳 */
static void set_state(state_machine_t *machine, system_state_t next_state, const char *reason)
{
    if (machine->state == next_state) {
        return;
    }

    APP_LOG(
        "[STATE] Transition: %s -> %s | reason: %s\n",
        state_machine_state_to_string(machine->state),
        state_machine_state_to_string(next_state),
        reason
    );
    (void)reason;
    machine->state = next_state;

    if (next_state != SYSTEM_STATE_MANUAL) {
        machine->manual_pump = MANUAL_PUMP_OFF;
    }
    if (next_state == SYSTEM_STATE_FILLING ||
        next_state == SYSTEM_STATE_DRAINING ||
        next_state == SYSTEM_STATE_HEATING) {
        machine->operation_started_ms = machine->port->now_ms();
    }
}

static app_err_t set_pump_output(state_machine_t *machine, pump_id_t pump, bool enabled)
{
    app_err_t result = machine->port->set_pump(pump, enabled);
    if (result == APP_OK) {
        if (pump == PUMP_FILL) {
            machine->fill_enabled = enabled;
        } else {
            machine->drain_enabled = enabled;
        }
    }
    return result;
}

static app_err_t set_heater_output(state_machine_t *machine, bool enabled)
{
    app_err_t result = machine->port->set_heater(enabled);
    if (result == APP_OK) {
        machine->heater_enabled = enabled;
    }
    return result;
}

/* 依次尝试关闭所有输出（加热器优先），保留并上报第一个错误 */
static app_err_t shutdown_outputs(state_machine_t *machine)
{
    app_err_t result = set_heater_output(machine, false);
    app_err_t error = set_pump_output(machine, PUMP_FILL, false);
    if (result == APP_OK) {
        result = error;
    }
    error = set_pump_output(machine, PUMP_DRAIN, false);
    if (result == APP_OK) {
        result = error;
    }
    return result;
}

/* 按“先关互斥输出、确认全关后再开启目标输出”的安全顺序刷新执行器 */
static app_err_t apply_outputs_for_state(state_machine_t *machine)
{
    bool fill_enabled = false;
    bool drain_enabled = false;
    bool heater_enabled = false;
    app_err_t result;

    switch (machine->state) {
        case SYSTEM_STATE_FILLING:
            fill_enabled = true;
            break;
        case SYSTEM_STATE_DRAINING:
            drain_enabled = true;
            break;
        case SYSTEM_STATE_HEATING:
            heater_enabled = true;
            break;
        case SYSTEM_STATE_MANUAL:
            fill_enabled = (machine->manual_pump == MANUAL_PUMP_FILL);
            drain_enabled = (machine->manual_pump == MANUAL_PUMP_DRAIN);
            break;
        case SYSTEM_STATE_IDLE:
        case SYSTEM_STATE_ERROR:
        default:
            break;
    }

    APP_LOG(
        "[ACTUATOR] Requested output | fill_pump=%s drain_pump=%s heater=%s\n",
        fill_enabled ? "ON" : "OFF",
        drain_enabled ? "ON" : "OFF",
        heater_enabled ? "ON" : "OFF"
    );

    if (!fill_enabled && !drain_enabled && !heater_enabled) {
        return shutdown_outputs(machine);
    }

    /* 先关闭非目标执行器，防止两台水泵或水泵与加热器同时开启 */
    if (!heater_enabled) {
        result = set_heater_output(machine, false);
        if (result != APP_OK) {
            return result;
        }
    }
    if (!fill_enabled) {
        result = set_pump_output(machine, PUMP_FILL, false);
        if (result != APP_OK) {
            return result;
        }
    }
    if (!drain_enabled) {
        result = set_pump_output(machine, PUMP_DRAIN, false);
        if (result != APP_OK) {
            return result;
        }
    }

    /* 所有需要关闭的执行器均已确认关闭后，再开启目标输出 */
    if (fill_enabled) {
        result = set_pump_output(machine, PUMP_FILL, true);
        if (result != APP_OK) {
            return result;
        }
    }
    if (drain_enabled) {
        result = set_pump_output(machine, PUMP_DRAIN, true);
        if (result != APP_OK) {
            return result;
        }
    }
    if (heater_enabled) {
        result = set_heater_output(machine, true);
        if (result != APP_OK) {
            return result;
        }
    }

    return APP_OK;
}

static app_err_t apply_state_outputs(state_machine_t *machine)
{
    system_state_t requested_state = machine->state;
    app_err_t result = apply_outputs_for_state(machine);

    if (result != APP_OK) {
        machine->actuator_fault = true;
        set_state(machine, SYSTEM_STATE_ERROR, "actuator command failed");
        if (requested_state == SYSTEM_STATE_FILLING ||
            requested_state == SYSTEM_STATE_DRAINING ||
            requested_state == SYSTEM_STATE_HEATING ||
            requested_state == SYSTEM_STATE_MANUAL) {
            /* 保留首次触发错误的返回值，同时尽力发出全部关断命令 */
            (void)shutdown_outputs(machine);
        }
    }

    return result;
}

/* 更新传感缓存；仅在有效读数时覆盖历史值，保留最后一次有效值以便诊断 */
static void update_sensor_context(state_machine_t *machine, const sensor_event_t *event)
{
    switch (event->type) {
        case SENSOR_EVENT_TEMPERATURE:
            machine->temperature_received = true;
            machine->temperature_valid = event->valid;
            if (event->valid) {
                machine->temperature_c = event->value.temperature_c;
            }
            APP_LOG(
                "[STATE] Sensor update | temperature valid=%s value=%.2f C\n",
                event->valid ? "true" : "false",
                (double)(event->valid ? event->value.temperature_c : machine->temperature_c)
            );
            break;
        case SENSOR_EVENT_LEVEL:
            machine->level_received = true;
            machine->level_valid = event->valid;
            if (event->valid) {
                machine->level_cm = event->value.level_cm;
            }
            APP_LOG(
                "[STATE] Sensor update | level valid=%s value=%.2f cm\n",
                event->valid ? "true" : "false",
                (double)(event->valid ? event->value.level_cm : machine->level_cm)
            );
            break;
        case SENSOR_EVENT_LUMINOSITY:
            machine->luminosity_received = true;
            machine->luminosity_valid = event->valid;
            if (event->valid) {
                machine->luminosity_raw = event->value.luminosity_raw;
            }
            APP_LOG(
                "[STATE] Sensor update | luminosity valid=%s value=%d\n",
                event->valid ? "true" : "false",
                event->valid ? event->value.luminosity_raw : machine->luminosity_raw
            );
            break;
    }
}

static bool has_required_sensor_data(const state_machine_t *machine)
{
    return machine->temperature_received && machine->level_received;
}

static bool has_critical_sensor_fault(const state_machine_t *machine)
{
    return (machine->temperature_received && !machine->temperature_valid) ||
           (machine->level_received && !machine->level_valid);
}

static bool has_finite_critical_readings(const state_machine_t *machine)
{
    return isfinite(machine->temperature_c) &&
           isfinite(machine->level_cm) &&
           (machine->level_cm >= 0.0f);
}

static void handle_idle_state(state_machine_t *machine)
{
    if (has_critical_sensor_fault(machine)) {
        set_state(machine, SYSTEM_STATE_ERROR, "critical sensor invalid while idle");
        return;
    }

    if (!has_required_sensor_data(machine)) {
        APP_LOG("[STATE] Staying in IDLE | waiting for first temperature and level readings\n");
        return;
    }

    /* 液位调节优先级高于加热：避免低水位干烧 */
    if (machine->level_cm > LEVEL_EMPTY_DISTANCE_CM) {
        set_state(machine, SYSTEM_STATE_FILLING, "level distance above empty threshold");
        return;
    }

    if (machine->level_cm < LEVEL_FULL_DISTANCE_CM) {
        set_state(machine, SYSTEM_STATE_DRAINING, "level distance below full threshold");
        return;
    }

    if (machine->temperature_c < TEMPERATURE_LOW_C) {
        set_state(machine, SYSTEM_STATE_HEATING, "temperature below low threshold");
        return;
    }

    APP_LOG("[STATE] Staying in IDLE | readings inside automatic limits\n");
}

static void handle_filling_state(state_machine_t *machine)
{
    if (has_critical_sensor_fault(machine)) {
        set_state(machine, SYSTEM_STATE_ERROR, "critical sensor invalid while filling");
        return;
    }

    if (machine->level_cm <= LEVEL_TARGET_DISTANCE_CM) {
        set_state(machine, SYSTEM_STATE_IDLE, "fill target level reached");
        return;
    }

    APP_LOG("[STATE] Staying in FILLING | level distance %.2f cm above target %.2f cm\n",
            (double)machine->level_cm, (double)LEVEL_TARGET_DISTANCE_CM);
}

static void handle_draining_state(state_machine_t *machine)
{
    if (has_critical_sensor_fault(machine)) {
        set_state(machine, SYSTEM_STATE_ERROR, "critical sensor invalid while draining");
        return;
    }

    if (machine->level_cm >= LEVEL_TARGET_DISTANCE_CM) {
        set_state(machine, SYSTEM_STATE_IDLE, "drain target level reached");
        return;
    }

    APP_LOG("[STATE] Staying in DRAINING | level distance %.2f cm below target %.2f cm\n",
            (double)machine->level_cm, (double)LEVEL_TARGET_DISTANCE_CM);
}

static void handle_heating_state(state_machine_t *machine)
{
    if (has_critical_sensor_fault(machine)) {
        set_state(machine, SYSTEM_STATE_ERROR, "critical sensor invalid while heating");
        return;
    }

    /* 距离大于 25 cm 说明水位过低，立即停机防干烧 */
    if (machine->level_cm > LEVEL_EMPTY_DISTANCE_CM) {
        set_state(machine, SYSTEM_STATE_IDLE, "water level too low for heating");
        return;
    }

    if (machine->temperature_c >= TEMPERATURE_TARGET_C) {
        set_state(machine, SYSTEM_STATE_IDLE, "temperature target reached");
        return;
    }

    APP_LOG("[STATE] Staying in HEATING | temperature %.2f C below target %.2f C\n",
            (double)machine->temperature_c, (double)TEMPERATURE_TARGET_C);
}

static void handle_manual_state(state_machine_t *machine)
{
    if (has_critical_sensor_fault(machine) || !has_finite_critical_readings(machine)) {
        set_state(machine, SYSTEM_STATE_ERROR, "critical sensor invalid while manual mode is active");
        return;
    }

    /* 手动模式依然受物理水位边界保护，防止溢出或抽空 */
    if ((machine->manual_pump == MANUAL_PUMP_FILL && machine->level_cm <= LEVEL_FULL_DISTANCE_CM) ||
        (machine->manual_pump == MANUAL_PUMP_DRAIN && machine->level_cm >= LEVEL_EMPTY_DISTANCE_CM)) {
        machine->manual_pump = MANUAL_PUMP_OFF;
        machine->operation_started_ms = 0U;
        APP_LOG("[STATE] Manual pump stopped at the water level limit\n");
    }
}

static void handle_error_state(state_machine_t *machine)
{
    if (machine->operation_timed_out) {
        APP_LOG("[STATE] Staying in ERROR | operation timeout requires ack or restart\n");
        return;
    }

    if (machine->actuator_fault) {
        APP_LOG("[STATE] Staying in ERROR | waiting for actuator shutdown\n");
        return;
    }

    if (has_critical_sensor_fault(machine)) {
        APP_LOG("[STATE] Staying in ERROR | waiting for critical sensors to recover\n");
        return;
    }

    set_state(machine, SYSTEM_STATE_IDLE, "error conditions cleared");
}

static void evaluate_state(state_machine_t *machine)
{
    APP_LOG("[STATE] Evaluating state: %s\n", state_machine_state_to_string(machine->state));

    switch (machine->state) {
        case SYSTEM_STATE_IDLE:
            handle_idle_state(machine);
            break;
        case SYSTEM_STATE_FILLING:
            handle_filling_state(machine);
            break;
        case SYSTEM_STATE_DRAINING:
            handle_draining_state(machine);
            break;
        case SYSTEM_STATE_HEATING:
            handle_heating_state(machine);
            break;
        case SYSTEM_STATE_MANUAL:
            handle_manual_state(machine);
            break;
        case SYSTEM_STATE_ERROR:
            handle_error_state(machine);
            break;
    }
}

app_err_t state_machine_init(state_machine_t *machine, const state_machine_port_t *port)
{
    if (machine == NULL || port == NULL ||
        port->set_pump == NULL || port->set_heater == NULL || port->now_ms == NULL) {
        return APP_ERR_INVALID_ARG;
    }

    machine->port = port;
    machine->state = SYSTEM_STATE_IDLE;
    machine->temperature_c = 0.0f;
    machine->level_cm = 0.0f;
    machine->luminosity_raw = 0;
    machine->temperature_received = false;
    machine->level_received = false;
    machine->luminosity_received = false;
    machine->temperature_valid = false;
    machine->level_valid = false;
    machine->luminosity_valid = false;
    machine->actuator_fault = false;
    machine->operation_started_ms = 0U;
    machine->operation_timed_out = false;
    machine->manual_pump = MANUAL_PUMP_OFF;
    machine->fill_enabled = false;
    machine->drain_enabled = false;
    machine->heater_enabled = false;

    APP_LOG("[STATE] Initialized state machine | initial_state=%s\n",
            state_machine_state_to_string(machine->state));

    return apply_state_outputs(machine);
}

app_err_t state_machine_process_sensor_event(state_machine_t *machine, const sensor_event_t *event)
{
    if (machine == NULL || event == NULL || machine->port == NULL) {
        return APP_ERR_INVALID_ARG;
    }

    APP_LOG("[STATE] Processing sensor event | type=%d current_state=%s\n",
            (int)event->type, state_machine_state_to_string(machine->state));
    update_sensor_context(machine, event);

    if (machine->actuator_fault) {
        return state_machine_retry_shutdown(machine);
    }

    evaluate_state(machine);
    return apply_state_outputs(machine);
}

app_err_t state_machine_retry_shutdown(state_machine_t *machine)
{
    app_err_t result;

    if (machine == NULL || machine->port == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    if (!machine->actuator_fault) {
        return APP_OK;
    }

    result = shutdown_outputs(machine);
    if (result != APP_OK) {
        return result;
    }

    machine->actuator_fault = false;
    handle_error_state(machine);
    return APP_OK;
}

app_err_t state_machine_check_operation_timeout(state_machine_t *machine, uint32_t now_ms)
{
    uint32_t timeout_ms;

    if (machine == NULL || machine->port == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    if (machine->operation_timed_out) {
        return APP_OK;
    }

    switch (machine->state) {
        case SYSTEM_STATE_FILLING:
            timeout_ms = FILLING_TIMEOUT_MS;
            break;
        case SYSTEM_STATE_DRAINING:
            timeout_ms = DRAINING_TIMEOUT_MS;
            break;
        case SYSTEM_STATE_HEATING:
            timeout_ms = HEATING_TIMEOUT_MS;
            break;
        case SYSTEM_STATE_MANUAL:
            if (machine->manual_pump == MANUAL_PUMP_OFF) {
                return APP_OK;
            }
            timeout_ms = (machine->manual_pump == MANUAL_PUMP_FILL)
                             ? FILLING_TIMEOUT_MS
                             : DRAINING_TIMEOUT_MS;
            break;
        default:
            return APP_OK;
    }

    /* 无符号差值比较：即使 32 位毫秒计数器跨越 0xFFFFFFFF 回绕也能正确判别 */
    if ((uint32_t)(now_ms - machine->operation_started_ms) < timeout_ms) {
        return APP_OK;
    }

    machine->operation_timed_out = true;
    set_state(machine, SYSTEM_STATE_ERROR, "operation duration limit reached");
    return apply_state_outputs(machine);
}

app_err_t state_machine_process_command(state_machine_t *machine, const control_command_t *command)
{
    app_err_t result;
    manual_pump_state_t previous_pump;

    if (machine == NULL || command == NULL || machine->port == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    if (command->type != CONTROL_COMMAND_SET_MANUAL_MODE &&
        command->type != CONTROL_COMMAND_SET_PUMP_STATE &&
        command->type != CONTROL_COMMAND_ACK_FAULT) {
        return APP_ERR_INVALID_ARG;
    }
    if (command->type == CONTROL_COMMAND_SET_PUMP_STATE &&
        command->pump != MANUAL_PUMP_FILL &&
        command->pump != MANUAL_PUMP_DRAIN) {
        return APP_ERR_INVALID_ARG;
    }

    result = state_machine_check_operation_timeout(machine, machine->port->now_ms());
    if (result != APP_OK) {
        return result;
    }

    /* 故障确认命令必须在拦截 ERROR 状态的守卫之前处理 */
    if (command->type == CONTROL_COMMAND_ACK_FAULT) {
        if (machine->actuator_fault) {
            return APP_ERR_INVALID_STATE;
        }
        if (machine->state == SYSTEM_STATE_ERROR && machine->operation_timed_out) {
            machine->operation_timed_out = false;
            machine->operation_started_ms = 0U;
            handle_error_state(machine);
            return apply_state_outputs(machine);
        }
        return APP_ERR_INVALID_STATE;
    }

    if (machine->actuator_fault || machine->operation_timed_out || machine->state == SYSTEM_STATE_ERROR) {
        return APP_ERR_INVALID_STATE;
    }

    if (command->type == CONTROL_COMMAND_SET_MANUAL_MODE) {
        if (!command->enabled) {
            if (machine->state != SYSTEM_STATE_MANUAL) {
                return APP_OK;
            }
            set_state(machine, SYSTEM_STATE_IDLE, "manual mode disabled");
            return apply_state_outputs(machine);
        }

        if (!has_required_sensor_data(machine) ||
            has_critical_sensor_fault(machine) ||
            !has_finite_critical_readings(machine)) {
            return APP_ERR_INVALID_STATE;
        }
        if (machine->state == SYSTEM_STATE_MANUAL) {
            return APP_OK;
        }

        machine->manual_pump = MANUAL_PUMP_OFF;
        set_state(machine, SYSTEM_STATE_MANUAL, "manual mode enabled");
        return apply_state_outputs(machine);
    }

    if (machine->state != SYSTEM_STATE_MANUAL) {
        return APP_ERR_INVALID_STATE;
    }

    previous_pump = machine->manual_pump;
    handle_manual_state(machine);
    if (machine->state == SYSTEM_STATE_ERROR) {
        result = apply_state_outputs(machine);
        return (result == APP_OK) ? APP_ERR_INVALID_STATE : result;
    }
    if (machine->manual_pump != previous_pump) {
        result = apply_state_outputs(machine);
        if (result != APP_OK) {
            return result;
        }
    }

    if (command->enabled) {
        if (command->pump == MANUAL_PUMP_FILL && machine->level_cm <= LEVEL_FULL_DISTANCE_CM) {
            return APP_ERR_INVALID_STATE;
        }
        if (command->pump == MANUAL_PUMP_DRAIN && machine->level_cm >= LEVEL_EMPTY_DISTANCE_CM) {
            return APP_ERR_INVALID_STATE;
        }
        if (machine->manual_pump != command->pump) {
            machine->manual_pump = command->pump;
            machine->operation_started_ms = machine->port->now_ms();
        }
    } else if (machine->manual_pump == command->pump) {
        machine->manual_pump = MANUAL_PUMP_OFF;
        machine->operation_started_ms = 0U;
    }

    return apply_state_outputs(machine);
}
