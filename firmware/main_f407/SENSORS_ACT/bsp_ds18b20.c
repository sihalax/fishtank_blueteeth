#include "bsp_ds18b20.h"

#include <stddef.h>

/*
 * [成员 B 负责] DS18B20 温度传感器默认桩实现，待阶段 2 补全 1-Wire 临界区时序与 CRC8。
 */
void bsp_ds18b20_init(void)
{
}

app_err_t sensor_temp_request(void)
{
    return APP_OK;
}

app_err_t sensor_temp_read_c(float *out_c)
{
    if (out_c == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    *out_c = 25.0f;
    return APP_OK;
}
