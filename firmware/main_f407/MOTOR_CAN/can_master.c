#include "can_master.h"

#include "can_protocol.h"
#include "pump_pid.h"

/*
 * [成员 A 负责] CAN 主站与电机子系统总入口默认桩实现，待阶段 5 补全收发与心跳监测。
 */
void can_master_init(void)
{
}

void motor_can_init(void)
{
    pump_pid_init();
    can_master_init();
}

app_err_t can_master_start_dosing(uint16_t volume_tenth_ml)
{
    (void)volume_tenth_ml;
    return APP_OK;
}

app_err_t can_master_stop_dosing(void)
{
    return APP_OK;
}

bool can_master_is_module_online(void)
{
    return false;
}
