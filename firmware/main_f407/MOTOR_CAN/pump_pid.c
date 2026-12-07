#include "pump_pid.h"

#include "bsp_flow.h"

/*
 * [成员 A 负责] 循环泵 PID 与造浪默认桩实现，待阶段 4 补全增量式 PID 与干转检测。
 */
static circ_pump_mode_t s_mode = CIRC_PUMP_MODE_OFF;
static float s_target_lpm = 0.0f;

void pump_pid_init(void)
{
    bsp_flow_init();
}

void circ_pump_set_mode(circ_pump_mode_t mode, float target_lpm)
{
    s_mode = mode;
    s_target_lpm = target_lpm;
}

void circ_pump_set_wave_params(float base_lpm, float amp_lpm, uint32_t period_ms)
{
    (void)base_lpm;
    (void)amp_lpm;
    (void)period_ms;
}

float circ_pump_get_flow_lpm(void)
{
    return bsp_flow_get_filtered_lpm();
}

uint16_t circ_pump_get_pwm_permille(void)
{
    (void)s_mode;
    (void)s_target_lpm;
    return 0U;
}
