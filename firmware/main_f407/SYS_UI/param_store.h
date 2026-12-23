#ifndef PARAM_STORE_H
#define PARAM_STORE_H

#include <stdint.h>
#include "core/app_err.h"

/*
 * [成员 C 负责] 基于板载 AT24C02 EEPROM 的运行阈值掉电保存（带 CRC16 校验与默认参数回退）。
 */
#define FEED_SCHED_SLOTS 3U /* 每日定时投喂槽位数量（早/中/晚最多 3 组） */

/* 单组每日定时投喂配置 */
typedef struct {
    uint8_t enabled;  /* 开关（0=关，1=开） */
    uint8_t hour;     /* 小时（0~23） */
    uint8_t min;      /* 分钟（0~59） */
    uint8_t feed_ml;  /* 投喂量（1~200 mL） */
} feed_sched_slot_t;

typedef struct {
    float             temp_low_c;
    float             temp_target_c;
    float             tds_change_ppm;
    float             circ_flow_lpm;
    float             level_full_cm;    /* 自动满缸距离（cm，越小水越深） */
    float             level_target_cm;  /* 自动目标液位距离（cm） */
    float             level_empty_cm;   /* 自动空缸距离（cm，越大水越浅） */
    feed_sched_slot_t sched[FEED_SCHED_SLOTS]; /* 每日定时投喂（最多 3 组） */
    uint16_t          crc16;
} system_params_t;

void      param_store_init(void);
app_err_t param_store_load(system_params_t *out);
app_err_t param_store_save(const system_params_t *params);

#endif /* PARAM_STORE_H */
