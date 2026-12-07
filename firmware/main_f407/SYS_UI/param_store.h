#ifndef PARAM_STORE_H
#define PARAM_STORE_H

#include <stdint.h>
#include "core/app_err.h"

/*
 * [成员 C 负责] 基于板载 AT24C02 EEPROM 的运行阈值掉电保存（带 CRC16 校验与默认参数回退）。
 */
typedef struct {
    float    temp_low_c;
    float    temp_target_c;
    float    tds_change_ppm;
    float    circ_flow_lpm;
    uint16_t crc16;
} system_params_t;

void      param_store_init(void);
app_err_t param_store_load(system_params_t *out);
app_err_t param_store_save(const system_params_t *params);

#endif /* PARAM_STORE_H */
