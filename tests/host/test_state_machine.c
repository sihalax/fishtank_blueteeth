#include "test_state_machine.h"

#include <math.h>
#include <stddef.h>

#include "core/state_machine.h"
#include "fake_port.h"
#include "unity.h"

/*
 * 状态机单元测试套件（参考 GustavoPellanda/IOT_Fish_Tank 的 55 条测试用例移植并扩展）。
 * 所有测试在主机上通过 fake_port 与假时钟运行，覆盖自动滞回、安全联锁、超时回绕及故障确认。
 */

static state_machine_t machine;

static app_err_t send_temperature(float temperature_c, bool valid)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_TEMPERATURE,
        .valid = valid,
        .value.temperature_c = temperature_c
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static app_err_t send_level(float distance_cm, bool valid)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_LEVEL,
        .valid = valid,
        .value.level_cm = distance_cm
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static app_err_t send_luminosity(int raw_value, bool valid)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_LUMINOSITY,
        .valid = valid,
        .value.luminosity_raw = raw_value
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static app_err_t send_tds(float ppm, bool valid)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_TDS,
        .valid = valid,
        .value.tds_ppm = ppm
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static app_err_t send_leak(bool leak)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_LEAK,
        .valid = true,
        .value.leak = leak
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static app_err_t send_float_low(bool float_low)
{
    sensor_event_t event = {
        .type = SENSOR_EVENT_FLOAT_LOW,
        .valid = true,
        .value.float_low = float_low
    };
    return state_machine_process_sensor_event(&machine, &event);
}

static void assert_state_and_outputs(system_state_t state, bool fill, bool drain, bool heater)
{
    const fake_port_state_t *outputs = fake_port_get_state();
    TEST_ASSERT_EQUAL_INT(state, machine.state);
    TEST_ASSERT_EQUAL_INT(fill, outputs->fill_enabled);
    TEST_ASSERT_EQUAL_INT(drain, outputs->drain_enabled);
    TEST_ASSERT_EQUAL_INT(heater, outputs->heater_enabled);
}

static void reset_machine(void)
{
    fake_port_reset();
    TEST_ASSERT_EQUAL(APP_OK, state_machine_init(&machine, fake_port_get()));
}

void setUp(void)
{
    reset_machine();
}

void tearDown(void)
{
    const fake_port_state_t *outputs = fake_port_get_state();
    TEST_ASSERT_FALSE_MESSAGE(outputs->command_log_overflow, "Actuator command history overflowed");
    TEST_ASSERT_FALSE_MESSAGE(outputs->conflicting_outputs_seen, "Mutually exclusive actuators overlapped");
}

static void start_heating(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 1. 初始化时关闭既有执行器输出并清空状态上下文 */
static void test_initialization_disables_actuators(void)
{
    TEST_ASSERT_EQUAL(APP_OK, fake_port_get()->set_pump(PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_init(&machine, fake_port_get()));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, fake_port_get()->set_heater(true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_init(&machine, fake_port_get()));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.temperature_received);
    TEST_ASSERT_FALSE(machine.level_received);
    TEST_ASSERT_FALSE(machine.luminosity_received);
    TEST_ASSERT_FALSE(machine.temperature_valid);
    TEST_ASSERT_FALSE(machine.level_valid);
    TEST_ASSERT_FALSE(machine.luminosity_valid);
    TEST_ASSERT_FALSE(machine.actuator_fault);
    TEST_ASSERT_TRUE(machine.operation_started_ms == 0U);
    TEST_ASSERT_FALSE(machine.operation_timed_out);
}

/* 2. 未收到首次液位读数前，仅低温不启动加热 */
static void test_temperature_alone_cannot_start_heating(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(20.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1000, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 3. 未收到首次温度读数前，仅低水位不启动补水 */
static void test_level_alone_cannot_start_filling(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
}

/* 4. 精确边界值（24 C、8 cm、25 cm）保持 IDLE */
static void test_idle_threshold_boundaries(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(24.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(8.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(25.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 5. 低水位时补水优先于加热 */
static void test_low_water_prevents_heating_from_idle(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(25.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
}

/* 6. 补水滞回：到达 14.0 cm 才停止 */
static void test_filling_stops_at_target(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(25.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(25.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 7. 高水位时排水优先于加热 */
static void test_high_water_starts_draining_before_heating(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);
}

/* 8. 排水滞回：到达 14.0 cm 才停止 */
static void test_draining_stops_at_target(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(8.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(13.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 9. 加热滞回：低于 24 C 启动，升至 26 C 停止 */
static void test_heating_temperature_hysteresis(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(25.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(26.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 10. 加热过程中距离恰好 25.0 cm 不中断，超过 25 cm 立即停加热 */
static void test_low_water_interrupts_heating(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_level(24.9f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
    TEST_ASSERT_EQUAL(APP_OK, send_level(25.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);

    TEST_ASSERT_EQUAL(APP_OK, send_level(25.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 11. 低水位停加热后先补水至目标，再恢复加热 */
static void test_heating_resumes_after_refilling(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 12. 加热过程中有效高水位不中断加热 */
static void test_high_water_does_not_interrupt_heating(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 13. 初始关键传感即无效时立刻进入 ERROR */
static void test_invalid_initial_sensor_enters_error(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 14. 任意自动状态下关键传感失效都必须切回 ERROR 并关断输出 */
static void test_critical_sensor_fault_stops_each_automatic_state(void)
{
    const struct {
        float temperature_c;
        float level_cm;
        system_state_t state;
    } scenarios[] = {
        {27.0f, 14.0f, SYSTEM_STATE_IDLE},
        {27.0f, 30.0f, SYSTEM_STATE_FILLING},
        {27.0f, 7.0f, SYSTEM_STATE_DRAINING},
        {23.0f, 14.0f, SYSTEM_STATE_HEATING}
    };
    size_t index;
    int sensor;

    for (index = 0; index < sizeof(scenarios) / sizeof(scenarios[0]); index++) {
        for (sensor = 0; sensor < 2; sensor++) {
            reset_machine();
            TEST_ASSERT_EQUAL(APP_OK, send_level(scenarios[index].level_cm, true));
            TEST_ASSERT_EQUAL(APP_OK, send_temperature(scenarios[index].temperature_c, true));
            TEST_ASSERT_EQUAL_INT(scenarios[index].state, machine.state);

            if (sensor == 0) {
                TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
            } else {
                TEST_ASSERT_EQUAL(APP_OK, send_level(0.0f, false));
            }
            assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
            TEST_ASSERT_FALSE(fake_port_get_state()->conflicting_outputs_seen);
        }
    }
}

/* 15. 无效读数不能覆盖最近一次有效传感值 */
static void test_invalid_readings_preserve_last_valid_values(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(-1000.0f, false));
    TEST_ASSERT_EQUAL(APP_OK, send_level(-1000.0f, false));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.0f, machine.temperature_c);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 14.0f, machine.level_cm);
    TEST_ASSERT_FALSE(machine.temperature_valid);
    TEST_ASSERT_FALSE(machine.level_valid);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 16. 光照属于非关键传感，失效不影响加热且保留旧值 */
static void test_luminosity_fault_does_not_stop_heating(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1200, true));
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(-1, false));
    TEST_ASSERT_TRUE(machine.luminosity_received);
    TEST_ASSERT_FALSE(machine.luminosity_valid);
    TEST_ASSERT_EQUAL_INT(1200, machine.luminosity_raw);
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 17. ERROR 恢复须等待全部已报故障的关键传感恢复有效 */
static void test_recovery_waits_for_both_critical_sensors(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL(APP_OK, send_level(0.0f, false));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1200, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 18. 从 ERROR 恢复到 IDLE 后，仍须等待尚未收到过的液位读数 */
static void test_recovery_still_waits_for_missing_sensor(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1200, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.level_received);
}

/* 19. 空指针及空端口参数返回 APP_ERR_INVALID_ARG 且不触碰执行器 */
static void test_null_arguments_return_invalid_arg(void)
{
    sensor_event_t event = {.type = SENSOR_EVENT_LEVEL, .valid = false};
    state_machine_port_t incomplete_port = *fake_port_get();
    size_t commands_before = fake_port_get_state()->command_count;

    incomplete_port.now_ms = NULL;

    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_init(NULL, fake_port_get()));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_init(&machine, NULL));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_init(&machine, &incomplete_port));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_process_sensor_event(NULL, &event));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_process_sensor_event(&machine, NULL));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_retry_shutdown(NULL));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_check_operation_timeout(NULL, 0U));
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
}

/* 20. 初始化时驱动失败需向上透传并进入故障重试流程 */
static void test_initialization_propagates_driver_failure(void)
{
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, state_machine_init(&machine, fake_port_get()));
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
    TEST_ASSERT_TRUE(machine.actuator_fault);
    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.actuator_fault);
}

/* 21. 补水泵驱动失败需透传错误且不宣称开启成功 */
static void test_pump_failure_is_returned_to_caller(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
    TEST_ASSERT_FALSE(fake_port_get_state()->fill_enabled);
    TEST_ASSERT_FALSE(fake_port_get_state()->heater_enabled);
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
    TEST_ASSERT_TRUE(machine.actuator_fault);
}

/* 22. 加热器驱动失败需透传错误且不宣称开启成功 */
static void test_heater_failure_is_returned_to_caller(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(23.0f, true));
    TEST_ASSERT_FALSE(fake_port_get_state()->heater_enabled);
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
    TEST_ASSERT_TRUE(machine.actuator_fault);
}

/* 23. 低水位停机时先关加热器，即便随后水泵关断失败 */
static void test_low_water_disables_heater_before_pump_failure(void)
{
    const fake_actuator_command_t *first_command;
    size_t commands_before;

    start_heating();
    commands_before = fake_port_get_state()->command_count;
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    first_command = &fake_port_get_state()->commands[commands_before];
    TEST_ASSERT_EQUAL_INT(FAKE_ACTUATOR_HEATER, first_command->actuator);
    TEST_ASSERT_FALSE(first_command->enabled);
}

/* 24. 加热器关断失败时，仍需继续尝试关断水泵 */
static void test_failed_heater_shutdown_still_attempts_pump_shutdown(void)
{
    size_t commands_before;

    start_heating();
    commands_before = fake_port_get_state()->command_count;
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
    TEST_ASSERT_EQUAL_UINT(commands_before + 3U, fake_port_get_state()->command_count);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, true);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.actuator_fault);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
}

/* 25. 进入 ERROR 时即便加热器关断失败，也不能遗漏关闭正在运行的补水泵 */
static void test_heater_shutdown_failure_does_not_leave_fill_pump_running(void)
{
    size_t commands_before;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);

    commands_before = fake_port_get_state()->command_count;
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL_UINT(commands_before + 3U, fake_port_get_state()->command_count);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 26. 进入 ERROR 时即便补水泵关断失败，也不能遗漏关闭正在运行的排水泵 */
static void test_fill_shutdown_failure_does_not_leave_drain_pump_running(void)
{
    size_t commands_before;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);

    commands_before = fake_port_get_state()->command_count;
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL_UINT(commands_before + 3U, fake_port_get_state()->command_count);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 27. 全关断时依次请求 heater -> fill -> drain 并返回首个错误 */
static void test_complete_shutdown_returns_first_error(void)
{
    const fake_port_state_t *outputs;
    size_t commands_before = fake_port_get_state()->command_count;

    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_ERR_TIMEOUT);
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_ERR_INVALID_STATE);
    fake_port_fail_next(FAKE_ACTUATOR_DRAIN_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_ERR_TIMEOUT, state_machine_init(&machine, fake_port_get()));

    outputs = fake_port_get_state();
    TEST_ASSERT_EQUAL_UINT(commands_before + 3U, outputs->command_count);
    TEST_ASSERT_EQUAL_INT(FAKE_ACTUATOR_HEATER, outputs->commands[commands_before].actuator);
    TEST_ASSERT_EQUAL_INT(FAKE_ACTUATOR_FILL_PUMP, outputs->commands[commands_before + 1U].actuator);
    TEST_ASSERT_EQUAL_INT(FAKE_ACTUATOR_DRAIN_PUMP, outputs->commands[commands_before + 2U].actuator);
    TEST_ASSERT_FALSE(outputs->commands[commands_before].enabled);
    TEST_ASSERT_FALSE(outputs->commands[commands_before + 1U].enabled);
    TEST_ASSERT_FALSE(outputs->commands[commands_before + 2U].enabled);
}

/* 28. 若水泵关断失败，严禁开启加热器 */
static void test_pump_shutdown_failure_prevents_heater_enable(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    fake_port_fail_next(FAKE_ACTUATOR_DRAIN_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(23.0f, true));
    TEST_ASSERT_FALSE(fake_port_get_state()->heater_enabled);
}

/* 29. 排水泵关断失败后经重试恢复，再切补水不能发生双泵重叠 */
static void test_filling_after_failed_drain_shutdown_does_not_overlap_pumps(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);

    fake_port_fail_next(FAKE_ACTUATOR_DRAIN_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, true, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_FALSE(fake_port_get_state()->conflicting_outputs_seen);
}

/* 30. 排水泵持续关断失败时，阻止任何开启补水泵的指令 */
static void test_failed_drain_shutdown_prevents_fill_enable(void)
{
    const fake_port_state_t *outputs;
    size_t commands_before;
    size_t index;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);

    fake_port_fail_next(FAKE_ACTUATOR_DRAIN_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, true, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    commands_before = fake_port_get_state()->command_count;
    fake_port_fail_next(FAKE_ACTUATOR_DRAIN_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(27.0f, true));

    outputs = fake_port_get_state();
    TEST_ASSERT_FALSE(outputs->fill_enabled);
    TEST_ASSERT_TRUE(outputs->drain_enabled);
    TEST_ASSERT_FALSE(outputs->heater_enabled);
    for (index = commands_before; index < outputs->command_count; index++) {
        TEST_ASSERT_FALSE(outputs->commands[index].enabled);
    }
    TEST_ASSERT_FALSE(outputs->conflicting_outputs_seen);
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
    TEST_ASSERT_TRUE(machine.actuator_fault);
}

/* 31. 多次关断重试失败期间持续阻断自动控制，成功关断后恢复 */
static void test_repeated_shutdown_failures_block_automatic_control(void)
{
    int attempt;

    start_heating();
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(26.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, true);

    for (attempt = 0; attempt < 3; attempt++) {
        const fake_port_state_t *outputs;
        size_t commands_before = fake_port_get_state()->command_count;
        size_t index;

        fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
        TEST_ASSERT_EQUAL(APP_FAIL, send_level(30.0f, true));
        assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, true);
        TEST_ASSERT_TRUE(machine.actuator_fault);

        outputs = fake_port_get_state();
        for (index = commands_before; index < outputs->command_count; index++) {
            TEST_ASSERT_FALSE(outputs->commands[index].enabled);
        }
    }

    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.actuator_fault);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
}

/* 32. 无传感事件时仅靠周期性 retry_shutdown 也能完成关断恢复 */
static void test_shutdown_retry_failure_without_events_remains_pending(void)
{
    start_heating();
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(26.0f, true));

    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_ERR_TIMEOUT);
    TEST_ASSERT_EQUAL(APP_ERR_TIMEOUT, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, true);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.actuator_fault);
}

/* 33. 关断成功后若关键传感仍无效，需留在 ERROR 直至传感恢复 */
static void test_shutdown_recovery_still_requires_valid_critical_sensors(void)
{
    start_heating();
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, send_temperature(0.0f, false));
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_FALSE(machine.actuator_fault);
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 34. 紧急关断也失败时保留最初触发故障的错误码 */
static void test_active_state_error_is_preserved_when_emergency_shutdown_fails(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_ERR_INVALID_STATE);
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_ERR_TIMEOUT);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, send_level(30.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    TEST_ASSERT_FALSE(machine.actuator_fault);
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 35. 无 pending 关断故障时 retry_shutdown 不发任何命令 */
static void test_shutdown_retry_without_fault_does_not_issue_commands(void)
{
    size_t commands_before;

    start_heating();
    commands_before = fake_port_get_state()->command_count;
    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 36. 补水恰好 5 分钟（300000 ms）边界触发超时 */
static void test_filling_timeout_boundary(void)
{
    uint32_t started_ms;
    size_t commands_before;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    started_ms = machine.operation_started_ms;
    commands_before = fake_port_get_state()->command_count;

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U - 1U));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
    TEST_ASSERT_FALSE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_FALSE(machine.actuator_fault);
}

/* 37. 排水恰好 5 分钟（300000 ms）边界触发超时 */
static void test_draining_timeout_boundary(void)
{
    uint32_t started_ms;
    size_t commands_before;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    started_ms = machine.operation_started_ms;
    commands_before = fake_port_get_state()->command_count;

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U - 1U));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
    TEST_ASSERT_FALSE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_FALSE(machine.actuator_fault);
}

/* 38. 加热恰好 60 分钟（3600000 ms）边界触发超时 */
static void test_heating_timeout_boundary(void)
{
    uint32_t started_ms;
    size_t commands_before;

    start_heating();
    started_ms = machine.operation_started_ms;
    commands_before = fake_port_get_state()->command_count;

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 3600000U - 1U));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
    TEST_ASSERT_FALSE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 3600000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_FALSE(machine.actuator_fault);
}

/* 39. 重复传感事件不延长正在运行操作的起始时间 */
static void test_sensor_events_do_not_extend_operation_timeout(void)
{
    const float levels[] = {30.0f, 7.0f, 14.0f};
    const float temperatures[] = {27.0f, 27.0f, 23.0f};
    const uint32_t limits_ms[] = {300000U, 300000U, 3600000U};
    size_t index;

    for (index = 0; index < 3U; index++) {
        uint32_t started_ms;

        reset_machine();
        TEST_ASSERT_EQUAL(APP_OK, send_temperature(temperatures[index], true));
        TEST_ASSERT_EQUAL(APP_OK, send_level(levels[index], true));
        started_ms = machine.operation_started_ms;

        fake_clock_advance(1000U);
        TEST_ASSERT_EQUAL(APP_OK, send_temperature(temperatures[index], true));
        TEST_ASSERT_EQUAL(APP_OK, send_level(levels[index], true));
        TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1000, true));
        TEST_ASSERT_TRUE(machine.operation_started_ms == started_ms);
        TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + limits_ms[index]));
        assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
        TEST_ASSERT_TRUE(machine.operation_timed_out);
    }
}

/* 40. 前一次操作完成回到 IDLE 后，新操作获得新的起始时间戳 */
static void test_new_operation_gets_a_fresh_start_time(void)
{
    uint32_t started_ms;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    fake_clock_set(123456U);
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    TEST_ASSERT_EQUAL_UINT32(123456U, machine.operation_started_ms);
    started_ms = machine.operation_started_ms;
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U - 1U));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 41. IDLE、无泵运行的 MANUAL、ERROR 不受操作超时限制 */
static void test_inactive_states_have_no_operation_timeout(void)
{
    const system_state_t states[] = {SYSTEM_STATE_IDLE, SYSTEM_STATE_MANUAL, SYSTEM_STATE_ERROR};
    size_t commands_before = fake_port_get_state()->command_count;
    size_t index;

    for (index = 0; index < 3U; index++) {
        machine.state = states[index];
        TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, 7200000U));
        assert_state_and_outputs(states[index], false, false, false);
        TEST_ASSERT_FALSE(machine.operation_timed_out);
    }
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
}

/* 42. 超时锁存后，传感恢复与 retry_shutdown 均不能自动解除 ERROR */
static void test_operation_timeout_blocks_automatic_recovery(void)
{
    size_t commands_before;

    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, machine.operation_started_ms + 3600000U));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(26.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_luminosity(1000, true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);

    commands_before = fake_port_get_state()->command_count;
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, machine.operation_started_ms + 7200000U));
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 43. 超时关断失败重试完成后，超时锁存依然保持有效 */
static void test_timeout_shutdown_failures_remain_blocked_after_recovery(void)
{
    const float levels[] = {30.0f, 7.0f, 14.0f};
    const float temperatures[] = {27.0f, 27.0f, 23.0f};
    const uint32_t limits_ms[] = {300000U, 300000U, 3600000U};
    const fake_actuator_id_t actuators[] = {FAKE_ACTUATOR_FILL_PUMP, FAKE_ACTUATOR_DRAIN_PUMP, FAKE_ACTUATOR_HEATER};
    size_t index;

    for (index = 0; index < 3U; index++) {
        size_t commands_before;

        reset_machine();
        TEST_ASSERT_EQUAL(APP_OK, send_temperature(temperatures[index], true));
        TEST_ASSERT_EQUAL(APP_OK, send_level(levels[index], true));
        commands_before = fake_port_get_state()->command_count;

        fake_port_fail_next(actuators[index], APP_FAIL);
        TEST_ASSERT_EQUAL(APP_FAIL, state_machine_check_operation_timeout(&machine, machine.operation_started_ms + limits_ms[index]));
        TEST_ASSERT_EQUAL_UINT(commands_before + 3U, fake_port_get_state()->command_count);
        assert_state_and_outputs(SYSTEM_STATE_ERROR, index == 0U, index == 1U, index == 2U);
        TEST_ASSERT_TRUE(machine.operation_timed_out);
        TEST_ASSERT_TRUE(machine.actuator_fault);

        fake_port_fail_next(actuators[index], APP_ERR_TIMEOUT);
        TEST_ASSERT_EQUAL(APP_ERR_TIMEOUT, state_machine_retry_shutdown(&machine));
        TEST_ASSERT_TRUE(machine.actuator_fault);
        TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
        assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
        TEST_ASSERT_FALSE(machine.actuator_fault);
        TEST_ASSERT_TRUE(machine.operation_timed_out);
        TEST_ASSERT_EQUAL(APP_OK, send_level(levels[index], true));
        assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    }
}

/* 44. 重新初始化可清除超时锁存标志 */
static void test_initialization_clears_operation_timeout(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, machine.operation_started_ms + 3600000U));
    TEST_ASSERT_TRUE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_init(&machine, fake_port_get()));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_started_ms == 0U);
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    start_heating();
    TEST_ASSERT_FALSE(machine.operation_timed_out);
}

/* 45. 32 位毫秒计数器跨越 0xFFFFFFFF 回绕时仍能精准判别超时（替代原 int64 负数时钟测试） */
static void test_timeout_is_wraparound_safe(void)
{
    size_t commands_before;

    fake_clock_set(0xFFFFF000U);
    start_heating();
    TEST_ASSERT_EQUAL_UINT32(0xFFFFF000U, machine.operation_started_ms);
    commands_before = fake_port_get_state()->command_count;

    /* 0xFFFFF000 + 3600000 - 1 发生 32 位回绕，但尚未达到 60 分钟期限 */
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, (uint32_t)(0xFFFFF000U + 3600000U - 1U)));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    TEST_ASSERT_EQUAL_UINT(commands_before, fake_port_get_state()->command_count);

    /* 恰好跨越回绕到达 3600000 ms，应触发超时 */
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, (uint32_t)(0xFFFFF000U + 3600000U)));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
}

/* 46. 首次检查时间已超过超时线时仍应立即判定超时 */
static void test_operation_timeout_after_deadline(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(30.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, machine.operation_started_ms + 300100U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
}

static app_err_t set_manual_mode(bool enabled)
{
    control_command_t command = {
        .type = CONTROL_COMMAND_SET_MANUAL_MODE,
        .pump = MANUAL_PUMP_OFF,
        .enabled = enabled
    };
    return state_machine_process_command(&machine, &command);
}

static app_err_t set_manual_pump(manual_pump_state_t pump, bool enabled)
{
    control_command_t command = {
        .type = CONTROL_COMMAND_SET_PUMP_STATE,
        .pump = pump,
        .enabled = enabled
    };
    return state_machine_process_command(&machine, &command);
}

static app_err_t send_ack_fault(void)
{
    control_command_t command = {
        .type = CONTROL_COMMAND_ACK_FAULT,
        .pump = MANUAL_PUMP_OFF,
        .enabled = false
    };
    return state_machine_process_command(&machine, &command);
}

static app_err_t set_maintenance_mode(bool enabled)
{
    control_command_t command = {
        .type = CONTROL_COMMAND_SET_MAINTENANCE_MODE,
        .pump = MANUAL_PUMP_OFF,
        .enabled = enabled
    };
    return state_machine_process_command(&machine, &command);
}

static app_err_t start_feeding(uint16_t volume_tenth_ml)
{
    control_command_t command = {
        .type = CONTROL_COMMAND_START_FEEDING,
        .pump = MANUAL_PUMP_OFF,
        .enabled = false,
        .volume_tenth_ml = volume_tenth_ml
    };
    return state_machine_process_command(&machine, &command);
}

/* 47. 进入手动模式需要有效关键传感读数，控制水泵需要先进入手动模式 */
static void test_manual_requires_valid_readings_and_mode(void)
{
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, set_manual_pump(MANUAL_PUMP_OFF, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 48. 进入 MANUAL 时必须停掉自动加热，且低温传感不会在 MANUAL 下重启加热 */
static void test_manual_entry_stops_automatic_outputs(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(22.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_FALSE(machine.heater_enabled);
}

/* 49. 手动水泵受独立安全边界（9 cm ~ 24 cm）保护，撞界自动停泵并留在 MANUAL */
static void test_manual_pumps_respect_level_limits(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, true, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(9.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, true, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_pump(MANUAL_PUMP_DRAIN, true));
}

/* 49b. 手动撞界停泵后切回自动（含 ±0.5cm 晃动），不会触发自动反向抽/补水 */
static void test_manual_limit_exit_does_not_trigger_auto_reversal(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));

    /* 手动补水撞 9.0cm 停泵 → 退出自动 → 即使晃动到 8.5cm 仍留在 IDLE 不抽水 */
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(9.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(false));
    TEST_ASSERT_EQUAL(APP_OK, send_level(8.5f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    /* 手动排水撞 24.0cm 停泵 → 退出自动 → 即使晃动到 24.5cm 仍留在 IDLE 不补水 */
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(false));
    TEST_ASSERT_EQUAL(APP_OK, send_level(24.5f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 50. 重复下发相同的手动命令不延长已开启水泵的超时计时 */
static void test_manual_updates_do_not_extend_timeout(void)
{
    uint32_t started_ms;

    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    started_ms = machine.operation_started_ms;
    fake_clock_advance(500U);
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, false));
    TEST_ASSERT_EQUAL(APP_OK, send_level(13.0f, true));
    TEST_ASSERT_TRUE_MESSAGE(machine.operation_started_ms == started_ms,
                             "Repeated manual requests must preserve the operation start time");
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, true, false, false);
}

/* 51. 手动进水/排水均受 5 分钟超时保护，超时后阻止模式切换 */
static void test_manual_pump_timeouts_block_mode_changes(void)
{
    manual_pump_state_t pump;

    for (pump = MANUAL_PUMP_FILL; pump <= MANUAL_PUMP_DRAIN; pump++) {
        uint32_t started_ms;

        reset_machine();
        TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
        TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
        TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
        TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(pump, true));
        started_ms = machine.operation_started_ms;
        TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U - 1U));
        TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_MANUAL, machine.state);
        TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 300000U));
        assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
        TEST_ASSERT_TRUE(machine.operation_timed_out);
        TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(false));
        TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(true));
    }
}

/* 52. 退出 MANUAL 关闭手动水泵后，自动控制逻辑正常接管 */
static void test_manual_exit_resumes_automatic_control(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(false));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_EQUAL_INT(MANUAL_PUMP_OFF, machine.manual_pump);
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 53. 手动切换水泵时若旧泵关断失败，阻止开启新泵 */
static void test_manual_switch_failure_blocks_other_pump(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    fake_port_fail_next(FAKE_ACTUATOR_FILL_PUMP, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_retry_shutdown(&machine));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 54. 进入 MANUAL 时若停止原自动设备失败，尽力关断全部输出 */
static void test_manual_entry_failure_attempts_complete_shutdown(void)
{
    start_heating();
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, set_manual_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.actuator_fault);
}

/* 55. 手动模式下关键传感无效或 NaN 立即停泵进入 ERROR */
static void test_manual_sensor_faults_stop_outputs(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, false));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, set_manual_mode(true));

    reset_machine();
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(NAN, true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

/* 56 (新增). ACK_FAULT 在传感正常时清除超时锁存并回到 IDLE */
static void test_ack_fault_clears_timeout_latch_and_returns_idle(void)
{
    start_heating();
    fake_clock_set(3600000U);
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, 3600000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, send_ack_fault());
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    /* 恢复后收到有效低温传感事件，可再次启动加热 */
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);
}

/* 57 (新增). 存在执行器未成功关断故障时，拒绝 ACK_FAULT */
static void test_ack_fault_rejected_while_actuator_fault_pending(void)
{
    start_heating();
    fake_port_fail_next(FAKE_ACTUATOR_HEATER, APP_FAIL);
    TEST_ASSERT_EQUAL(APP_FAIL, state_machine_check_operation_timeout(&machine, 3600000U));
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_TRUE(machine.actuator_fault);

    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, send_ack_fault());
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
}

/* 58 (新增). 无可确认的超时故障时，拒绝 ACK_FAULT */
static void test_ack_fault_rejected_when_no_timeout_fault(void)
{
    /* IDLE 状态下无故障 */
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, send_ack_fault());

    /* 仅传感故障导致的 ERROR（非超时锁存）也不可通过 ACK_FAULT 直接清除 */
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    TEST_ASSERT_EQUAL_INT(SYSTEM_STATE_ERROR, machine.state);
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, send_ack_fault());
}

/* 59 (新增). 确认超时时若关键传感仍无效，清除超时锁存但停留在 ERROR 等待传感恢复 */
static void test_ack_fault_waits_for_sensor_recovery_if_sensor_invalid(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, 3600000U));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(0.0f, false));
    TEST_ASSERT_TRUE(machine.operation_timed_out);
    TEST_ASSERT_FALSE(machine.temperature_valid);

    TEST_ASSERT_EQUAL(APP_OK, send_ack_fault());
    TEST_ASSERT_FALSE(machine.operation_timed_out);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(25.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 维护模式（MAINTENANCE）测试 */
static void test_maintenance_entry_stops_all_outputs(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(25.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);

    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_MAINTENANCE, false, false, false);
}

static void test_maintenance_exit_returns_idle(void)
{
    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_MAINTENANCE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(false));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_maintenance_ignores_sensor_events(void)
{
    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_MAINTENANCE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(23.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(25.1f, true));
    assert_state_and_outputs(SYSTEM_STATE_MAINTENANCE, false, false, false);
}

static void test_maintenance_entry_is_idempotent(void)
{
    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(true));
    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(true));
    assert_state_and_outputs(SYSTEM_STATE_MAINTENANCE, false, false, false);
}

static void test_maintenance_exit_when_not_in_maintenance(void)
{
    TEST_ASSERT_EQUAL(APP_OK, set_maintenance_mode(false));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 喂食（FEEDING）测试 */
static void test_feeding_entry_records_volume(void)
{
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    assert_state_and_outputs(SYSTEM_STATE_FEEDING, false, false, false);
    TEST_ASSERT_EQUAL_UINT(100U, machine.feeding_volume_tenth_ml);
}

static void test_feeding_rejects_zero_volume(void)
{
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, start_feeding(0));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_feeding_entry_is_idempotent(void)
{
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(200));
    assert_state_and_outputs(SYSTEM_STATE_FEEDING, false, false, false);
    TEST_ASSERT_EQUAL_UINT(100U, machine.feeding_volume_tenth_ml);
}

static void test_feeding_dose_completed_returns_idle(void)
{
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_DOSE_COMPLETED));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_feeding_dose_fault_enters_error(void)
{
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_DOSE_FAULT));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

static void test_feeding_timeout_enters_error(void)
{
    uint32_t started_ms;

    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    started_ms = machine.operation_started_ms;

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 60000U - 1U));
    assert_state_and_outputs(SYSTEM_STATE_FEEDING, false, false, false);
    TEST_ASSERT_FALSE(machine.operation_timed_out);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 60000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
}

static void test_feeding_async_event_wrong_state_ignored(void)
{
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_DOSE_COMPLETED));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 换水（WATER_CHANGE）测试 */
static void test_water_change_triggered_by_high_tds(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, send_tds(500.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_WATER_CHANGE, false, true, false);
    TEST_ASSERT_EQUAL_INT(WATER_CHANGE_PHASE_DRAIN, machine.water_change_phase);
}

static void test_water_change_drain_then_fill(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_tds(500.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_WATER_CHANGE, false, true, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(24.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_WATER_CHANGE, true, false, false);
    TEST_ASSERT_EQUAL_INT(WATER_CHANGE_PHASE_FILL, machine.water_change_phase);
}

static void test_water_change_fill_completes(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_tds(500.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(24.0f, true));

    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_water_change_critical_fault_enters_error(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_tds(500.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_WATER_CHANGE, false, true, false);

    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, false));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
}

static void test_water_change_timeout_enters_error(void)
{
    uint32_t started_ms;

    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_tds(500.0f, true));
    started_ms = machine.operation_started_ms;

    TEST_ASSERT_EQUAL(APP_OK, state_machine_check_operation_timeout(&machine, started_ms + 600000U));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.operation_timed_out);
}

static void test_water_change_normal_tds_does_not_trigger(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_tds(300.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 异步故障事件（干转/节点离线）测试 */
static void test_pump_dry_run_enters_error(void)
{
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_PUMP_DRY_RUN));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.pump_dry_run);
}

static void test_can_module_offline_returns_idle(void)
{
    TEST_ASSERT_EQUAL(APP_OK, start_feeding(100));
    assert_state_and_outputs(SYSTEM_STATE_FEEDING, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_CAN_MODULE_OFFLINE));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_TRUE(machine.module_offline);
}

static void test_can_module_online_clears_flag(void)
{
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_CAN_MODULE_OFFLINE));
    TEST_ASSERT_TRUE(machine.module_offline);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_CAN_MODULE_ONLINE));
    TEST_ASSERT_FALSE(machine.module_offline);
}

static void test_feeding_rejected_when_module_offline(void)
{
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_CAN_MODULE_OFFLINE));
    TEST_ASSERT_TRUE(machine.module_offline);

    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, start_feeding(100));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

/* 漏水锁存与浮球低水位软件联锁测试 */
static void test_leak_stops_outputs_and_latches_error(void)
{
    start_heating();
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);

    TEST_ASSERT_EQUAL(APP_OK, send_leak(true));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.leak_latched);
}

static void test_leak_latch_persists_after_probe_dries(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_leak(true));
    TEST_ASSERT_EQUAL(APP_OK, send_leak(false));
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.leak_latched);
}

static void test_leak_ack_rejected_while_still_leaking(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_leak(true));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_STATE, send_ack_fault());
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);
    TEST_ASSERT_TRUE(machine.leak_latched);
}

static void test_leak_ack_returns_idle_after_probe_dries(void)
{
    start_heating();
    TEST_ASSERT_EQUAL(APP_OK, send_leak(true));
    TEST_ASSERT_EQUAL(APP_OK, send_leak(false));
    TEST_ASSERT_EQUAL(APP_OK, send_ack_fault());
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
    TEST_ASSERT_FALSE(machine.leak_latched);
}

static void test_float_low_interrupts_heating(void)
{
    start_heating();
    assert_state_and_outputs(SYSTEM_STATE_HEATING, false, false, true);

    TEST_ASSERT_EQUAL(APP_OK, send_float_low(true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_float_low_blocks_heating_but_allows_filling(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_float_low(true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(22.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    /* 水位低于空缸阈值时仍允许补水 */
    TEST_ASSERT_EQUAL(APP_OK, send_level(26.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
}

/* 运行时自定义液位/温度/TDS 阈值测试（适配不同尺寸鱼缸） */
static void test_custom_level_thresholds_drive_auto_control(void)
{
    control_command_t cmd = {
        .type = CONTROL_COMMAND_SET_THRESHOLDS,
        .thresholds = {
            .level_full_cm = 6.0f,
            .level_target_cm = 12.0f,
            .level_empty_cm = 20.0f,
            .temp_low_c = 24.0f,
            .temp_target_c = 26.0f,
            .tds_high_ppm = 400.0f
        }
    };
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_command(&machine, &cmd));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));

    /* 新空缸线 20cm：20.5cm 触发补水，到 12cm 停 */
    TEST_ASSERT_EQUAL(APP_OK, send_level(20.5f, true));
    assert_state_and_outputs(SYSTEM_STATE_FILLING, true, false, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(12.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);

    /* 新满缸线 6cm：5.5cm 触发排水，到 12cm 停 */
    TEST_ASSERT_EQUAL(APP_OK, send_level(5.5f, true));
    assert_state_and_outputs(SYSTEM_STATE_DRAINING, false, true, false);
    TEST_ASSERT_EQUAL(APP_OK, send_level(12.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

static void test_custom_level_thresholds_update_manual_bounds(void)
{
    state_machine_thresholds_t th = {
        .level_full_cm = 6.0f,
        .level_target_cm = 12.0f,
        .level_empty_cm = 20.0f,
        .temp_low_c = 24.0f,
        .temp_target_c = 26.0f,
        .tds_high_ppm = 400.0f
    };
    TEST_ASSERT_EQUAL(APP_OK, state_machine_set_thresholds(&machine, &th));
    TEST_ASSERT_EQUAL(APP_OK, send_level(12.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(27.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, set_manual_mode(true));

    /* 手动上限自动联动为 6+1=7cm，下限为 20-1=19cm */
    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_FILL, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(7.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, set_manual_pump(MANUAL_PUMP_DRAIN, true));
    TEST_ASSERT_EQUAL(APP_OK, send_level(19.0f, true));
    assert_state_and_outputs(SYSTEM_STATE_MANUAL, false, false, false);
}

static void test_invalid_thresholds_are_rejected(void)
{
    /* 小于 3cm 盲区、顺序倒挂、或手动区间过窄（empty-full <= 2cm）均拒绝，原默认值保持不变 */
    state_machine_thresholds_t bad_blind  = {2.0f, 12.0f, 20.0f, 24.0f, 26.0f, 400.0f};
    state_machine_thresholds_t bad_order  = {10.0f, 9.0f, 20.0f, 24.0f, 26.0f, 400.0f};
    state_machine_thresholds_t bad_narrow = {10.0f, 11.0f, 12.0f, 24.0f, 26.0f, 400.0f};

    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_set_thresholds(&machine, &bad_blind));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_set_thresholds(&machine, &bad_order));
    TEST_ASSERT_EQUAL(APP_ERR_INVALID_ARG, state_machine_set_thresholds(&machine, &bad_narrow));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 8.0f, machine.thresholds.level_full_cm);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, machine.thresholds.level_empty_cm);
}

static void test_clear_pump_dry_run_recovers_to_idle(void)
{
    TEST_ASSERT_EQUAL(APP_OK, send_level(14.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, send_temperature(26.0f, true));
    TEST_ASSERT_EQUAL(APP_OK, state_machine_process_async_event(&machine, ASYNC_EVENT_PUMP_DRY_RUN));
    TEST_ASSERT_TRUE(machine.pump_dry_run);
    assert_state_and_outputs(SYSTEM_STATE_ERROR, false, false, false);

    TEST_ASSERT_EQUAL(APP_OK, state_machine_clear_pump_dry_run(&machine));
    TEST_ASSERT_FALSE(machine.pump_dry_run);
    assert_state_and_outputs(SYSTEM_STATE_IDLE, false, false, false);
}

void register_state_machine_tests(void)
{
    RUN_TEST(test_initialization_disables_actuators);
    RUN_TEST(test_temperature_alone_cannot_start_heating);
    RUN_TEST(test_level_alone_cannot_start_filling);
    RUN_TEST(test_idle_threshold_boundaries);
    RUN_TEST(test_low_water_prevents_heating_from_idle);
    RUN_TEST(test_filling_stops_at_target);
    RUN_TEST(test_high_water_starts_draining_before_heating);
    RUN_TEST(test_draining_stops_at_target);
    RUN_TEST(test_heating_temperature_hysteresis);
    RUN_TEST(test_low_water_interrupts_heating);
    RUN_TEST(test_heating_resumes_after_refilling);
    RUN_TEST(test_high_water_does_not_interrupt_heating);
    RUN_TEST(test_invalid_initial_sensor_enters_error);
    RUN_TEST(test_critical_sensor_fault_stops_each_automatic_state);
    RUN_TEST(test_invalid_readings_preserve_last_valid_values);
    RUN_TEST(test_luminosity_fault_does_not_stop_heating);
    RUN_TEST(test_recovery_waits_for_both_critical_sensors);
    RUN_TEST(test_recovery_still_waits_for_missing_sensor);
    RUN_TEST(test_null_arguments_return_invalid_arg);
    RUN_TEST(test_initialization_propagates_driver_failure);
    RUN_TEST(test_pump_failure_is_returned_to_caller);
    RUN_TEST(test_heater_failure_is_returned_to_caller);
    RUN_TEST(test_low_water_disables_heater_before_pump_failure);
    RUN_TEST(test_failed_heater_shutdown_still_attempts_pump_shutdown);
    RUN_TEST(test_heater_shutdown_failure_does_not_leave_fill_pump_running);
    RUN_TEST(test_fill_shutdown_failure_does_not_leave_drain_pump_running);
    RUN_TEST(test_complete_shutdown_returns_first_error);
    RUN_TEST(test_pump_shutdown_failure_prevents_heater_enable);
    RUN_TEST(test_filling_after_failed_drain_shutdown_does_not_overlap_pumps);
    RUN_TEST(test_failed_drain_shutdown_prevents_fill_enable);
    RUN_TEST(test_repeated_shutdown_failures_block_automatic_control);
    RUN_TEST(test_shutdown_retry_failure_without_events_remains_pending);
    RUN_TEST(test_shutdown_recovery_still_requires_valid_critical_sensors);
    RUN_TEST(test_active_state_error_is_preserved_when_emergency_shutdown_fails);
    RUN_TEST(test_shutdown_retry_without_fault_does_not_issue_commands);
    RUN_TEST(test_filling_timeout_boundary);
    RUN_TEST(test_draining_timeout_boundary);
    RUN_TEST(test_heating_timeout_boundary);
    RUN_TEST(test_sensor_events_do_not_extend_operation_timeout);
    RUN_TEST(test_new_operation_gets_a_fresh_start_time);
    RUN_TEST(test_inactive_states_have_no_operation_timeout);
    RUN_TEST(test_operation_timeout_blocks_automatic_recovery);
    RUN_TEST(test_timeout_shutdown_failures_remain_blocked_after_recovery);
    RUN_TEST(test_initialization_clears_operation_timeout);
    RUN_TEST(test_timeout_is_wraparound_safe);
    RUN_TEST(test_operation_timeout_after_deadline);
    RUN_TEST(test_manual_requires_valid_readings_and_mode);
    RUN_TEST(test_manual_entry_stops_automatic_outputs);
    RUN_TEST(test_manual_pumps_respect_level_limits);
    RUN_TEST(test_manual_limit_exit_does_not_trigger_auto_reversal);
    RUN_TEST(test_manual_updates_do_not_extend_timeout);
    RUN_TEST(test_manual_pump_timeouts_block_mode_changes);
    RUN_TEST(test_manual_exit_resumes_automatic_control);
    RUN_TEST(test_manual_switch_failure_blocks_other_pump);
    RUN_TEST(test_manual_entry_failure_attempts_complete_shutdown);
    RUN_TEST(test_manual_sensor_faults_stop_outputs);
    RUN_TEST(test_ack_fault_clears_timeout_latch_and_returns_idle);
    RUN_TEST(test_ack_fault_rejected_while_actuator_fault_pending);
    RUN_TEST(test_ack_fault_rejected_when_no_timeout_fault);
    RUN_TEST(test_ack_fault_waits_for_sensor_recovery_if_sensor_invalid);
    RUN_TEST(test_maintenance_entry_stops_all_outputs);
    RUN_TEST(test_maintenance_exit_returns_idle);
    RUN_TEST(test_maintenance_ignores_sensor_events);
    RUN_TEST(test_maintenance_entry_is_idempotent);
    RUN_TEST(test_maintenance_exit_when_not_in_maintenance);
    RUN_TEST(test_feeding_entry_records_volume);
    RUN_TEST(test_feeding_rejects_zero_volume);
    RUN_TEST(test_feeding_entry_is_idempotent);
    RUN_TEST(test_feeding_dose_completed_returns_idle);
    RUN_TEST(test_feeding_dose_fault_enters_error);
    RUN_TEST(test_feeding_timeout_enters_error);
    RUN_TEST(test_feeding_async_event_wrong_state_ignored);
    RUN_TEST(test_water_change_triggered_by_high_tds);
    RUN_TEST(test_water_change_drain_then_fill);
    RUN_TEST(test_water_change_fill_completes);
    RUN_TEST(test_water_change_critical_fault_enters_error);
    RUN_TEST(test_water_change_timeout_enters_error);
    RUN_TEST(test_water_change_normal_tds_does_not_trigger);
    RUN_TEST(test_pump_dry_run_enters_error);
    RUN_TEST(test_can_module_offline_returns_idle);
    RUN_TEST(test_can_module_online_clears_flag);
    RUN_TEST(test_feeding_rejected_when_module_offline);
    RUN_TEST(test_leak_stops_outputs_and_latches_error);
    RUN_TEST(test_leak_latch_persists_after_probe_dries);
    RUN_TEST(test_leak_ack_rejected_while_still_leaking);
    RUN_TEST(test_leak_ack_returns_idle_after_probe_dries);
    RUN_TEST(test_float_low_interrupts_heating);
    RUN_TEST(test_float_low_blocks_heating_but_allows_filling);
    RUN_TEST(test_custom_level_thresholds_drive_auto_control);
    RUN_TEST(test_custom_level_thresholds_update_manual_bounds);
    RUN_TEST(test_invalid_thresholds_are_rejected);
    RUN_TEST(test_clear_pump_dry_run_recovers_to_idle);
}
