#include "bsp_tds.h"

#include <stddef.h>

/*
 * [成员 B 负责] TDS 采集默认桩实现，待阶段 2 补全 ADC1+DMA 采集与温度补偿换算。
 */
void bsp_tds_init(void)
{
}

app_err_t sensor_tds_read_ppm(float temp_c, float *out_ppm)
{
    (void)temp_c;
    if (out_ppm == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    *out_ppm = 150.0f;
    return APP_OK;
}
