#include "bsp_actuators.h"

#include "bsp_ds18b20.h"
#include "bsp_dwt.h"
#include "bsp_hcsr04.h"
#include "bsp_safety_io.h"
#include "bsp_tds.h"

/*
 * [成员 B 负责] 开关执行器及传感器子系统初始化默认桩实现，待阶段 2 补全 GPIO 控制。
 */
void bsp_actuators_init(void)
{
}

void sensors_act_init(void)
{
    /* 先关闭全部执行器再初始化传感器，避免上电瞬间误触发 */
    bsp_actuators_init();
    bsp_dwt_init();
    bsp_ds18b20_init();
    bsp_hcsr04_init();
    bsp_tds_init();
    bsp_safety_io_init();
}

app_err_t actuator_set_pump(pump_id_t pump, bool enabled)
{
    (void)pump;
    (void)enabled;
    return APP_OK;
}

app_err_t actuator_set_heater(bool enabled)
{
    (void)enabled;
    return APP_OK;
}
