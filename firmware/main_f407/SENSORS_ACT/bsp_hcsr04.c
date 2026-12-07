#include "bsp_hcsr04.h"

#include <stddef.h>

/*
 * [成员 B 负责] HC-SR04 液位驱动默认桩实现，待阶段 2 补全输入捕获与中值滤波。
 */
void bsp_hcsr04_init(void)
{
}

app_err_t sensor_level_read_cm(float *out_cm)
{
    if (out_cm == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    *out_cm = 14.0f;
    return APP_OK;
}
