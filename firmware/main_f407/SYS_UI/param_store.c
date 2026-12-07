#include "param_store.h"

#include <stddef.h>

/*
 * [成员 C 负责] 参数存储默认桩实现，待第 3 周补全 AT24C02 I2C 读写与 CRC16 校验。
 */
void param_store_init(void)
{
}

app_err_t param_store_load(system_params_t *out)
{
    if (out == NULL) {
        return APP_ERR_INVALID_ARG;
    }
    out->temp_low_c = 24.0f;
    out->temp_target_c = 26.0f;
    out->tds_change_ppm = 400.0f;
    out->circ_flow_lpm = 1.5f;
    out->crc16 = 0U;
    return APP_OK;
}

app_err_t param_store_save(const system_params_t *params)
{
    (void)params;
    return APP_OK;
}
