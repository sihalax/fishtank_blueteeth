#include <stddef.h>

#include "can_master.h"
#include "pump_pid.h"
#include "doser_local.h"

/*
 * [成员 A 负责] 单板系统 MOTOR_CAN 子系统总控入口：
 *   1. pump_pid_init()   -> 385 循环泵闭环 PID + 正弦造浪（PC6 / TIM3_CH1, PB7 / TIM4_CH2）
 *   2. doser_local_init()-> 卡默尔 12V 蠕动泵本地直驱（PE5 / TIM9_CH1, 1 kHz PWM）
 */

void can_master_init(void)
{
    doser_local_init();
}

void motor_can_init(void)
{
    pump_pid_init();
    can_master_init();
}

app_err_t can_master_start_dosing(uint16_t volume_tenth_ml)
{
    return doser_local_start_tenth_ml(volume_tenth_ml);
}

app_err_t can_master_stop_dosing(void)
{
    doser_local_stop_normal();
    return APP_OK;
}

app_err_t can_master_send_estop(void)
{
    doser_local_stop_emergency(DOSER_ERR_ESTOP);
    return APP_OK;
}

bool can_master_is_module_online(void)
{
    return true;
}

void can_master_get_doser_info(can_master_doser_info_t *out)
{
    doser_local_status_t ds;

    if (out == NULL) {
        return;
    }

    doser_local_get_status(&ds);
    out->online         = true;
    out->state          = ds.state;
    out->progress_pct   = ds.progress_pct;
    out->dosed_tenth_ml = ds.dosed_tenth_ml;
    out->fault_code     = ds.fault_code;
    out->rx_frame_cnt   = 0U;
    out->hb_rx_cnt      = 0U;
}
