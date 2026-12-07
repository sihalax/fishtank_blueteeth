#include "bsp_safety_io.h"

/*
 * [成员 B 负责] 安全开关输入默认桩实现，待阶段 2 补全 GPIO 配置与消抖。
 */
void bsp_safety_io_init(void)
{
}

bool sensor_is_leaking(void)
{
    return false;
}

bool sensor_is_float_low(void)
{
    return false;
}
