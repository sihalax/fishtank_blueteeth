#include "fake_port.h"

/*
 * 主机单元测试用模拟端口实现：记录命令序列、检测输出冲突、注入一次性驱动错误并提供可控毫秒时钟。
 */

static fake_port_state_t outputs;
static app_err_t next_errors[FAKE_ACTUATOR_COUNT];
static uint32_t fake_now_ms;

static app_err_t apply_command(fake_actuator_id_t actuator, bool enabled)
{
    app_err_t error;

    if (outputs.command_count < FAKE_ACTUATOR_COMMAND_CAPACITY) {
        outputs.commands[outputs.command_count].actuator = actuator;
        outputs.commands[outputs.command_count].enabled = enabled;
        outputs.command_count++;
    } else {
        outputs.command_log_overflow = true;
    }

    error = next_errors[actuator];
    next_errors[actuator] = APP_OK;
    if (error != APP_OK) {
        return error;
    }

    switch (actuator) {
        case FAKE_ACTUATOR_FILL_PUMP:
            outputs.fill_enabled = enabled;
            break;
        case FAKE_ACTUATOR_DRAIN_PUMP:
            outputs.drain_enabled = enabled;
            break;
        case FAKE_ACTUATOR_HEATER:
            outputs.heater_enabled = enabled;
            break;
        case FAKE_ACTUATOR_COUNT:
        default:
            return APP_ERR_INVALID_ARG;
    }

    if ((outputs.fill_enabled && outputs.drain_enabled) ||
        (outputs.heater_enabled && (outputs.fill_enabled || outputs.drain_enabled))) {
        outputs.conflicting_outputs_seen = true;
    }

    return APP_OK;
}

static app_err_t fake_set_pump(pump_id_t pump, bool enabled)
{
    if (pump == PUMP_FILL) {
        return apply_command(FAKE_ACTUATOR_FILL_PUMP, enabled);
    }
    if (pump == PUMP_DRAIN) {
        return apply_command(FAKE_ACTUATOR_DRAIN_PUMP, enabled);
    }
    return APP_ERR_INVALID_ARG;
}

static app_err_t fake_set_heater(bool enabled)
{
    return apply_command(FAKE_ACTUATOR_HEATER, enabled);
}

static uint32_t fake_now_ms_cb(void)
{
    return fake_now_ms;
}

static const state_machine_port_t fake_port_instance = {
    .set_pump = fake_set_pump,
    .set_heater = fake_set_heater,
    .now_ms = fake_now_ms_cb
};

void fake_port_reset(void)
{
    size_t i;
    outputs = (fake_port_state_t){0};
    for (i = 0; i < FAKE_ACTUATOR_COUNT; i++) {
        next_errors[i] = APP_OK;
    }
    fake_now_ms = 0U;
}

const fake_port_state_t *fake_port_get_state(void)
{
    return &outputs;
}

void fake_port_fail_next(fake_actuator_id_t actuator, app_err_t error)
{
    if (actuator < FAKE_ACTUATOR_COUNT) {
        next_errors[actuator] = error;
    }
}

void fake_clock_set(uint32_t now_ms)
{
    fake_now_ms = now_ms;
}

void fake_clock_advance(uint32_t delta_ms)
{
    fake_now_ms += delta_ms;
}

const state_machine_port_t *fake_port_get(void)
{
    return &fake_port_instance;
}
