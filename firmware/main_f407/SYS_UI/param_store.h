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
    float    level_full_cm;    /* 自动满缸距离（cm，越小水越深） */
    float    level_target_cm;  /* 自动目标液位距离（cm） */
    float    level_empty_cm;   /* 自动空缸距离（cm，越大水越浅） */
    uint8_t  sched_enabled;    /* 每日定时投喂开关（0=关，1=开） */
    uint8_t  sched_hour;       /* 每日定时投喂小时（0~23） */
    uint8_t  sched_min;        /* 每日定时投喂分钟（0~59） */
    uint8_t  sched_feed_ml;    /* 每日定时投喂量（1~200 mL） */
    uint16_t crc16;
} system_params_t;

void      param_store_init(void);
app_err_t param_store_load(system_params_t *out);
app_err_t param_store_save(const system_params_t *params);

#endif /* PARAM_STORE_H */
