#include "param_store.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "si2c.h"

/*
 * [成员 C 负责] 基于板载 AT24C02 EEPROM 的运行阈值掉电保存。
 * 底层 I2C 总线委托给 BSP/si2c.c，本文件只负责：
 *   1. AT24C02 地址与 5ms 内部擦写等待（RTOS 运行期用 vTaskDelay 让出 CPU）；
 *   2. CRC16-MODBUS 校验 + 数值范围合法性检查；
 *   3. 空片或数据损坏时自动回退安全默认值。
 */

#define AT24C02_DEV_ADDR_7BIT   0x50U  /* AT24C02 7 位器件地址（A2=A1=A0=0） */
#define AT24C02_PARAM_BASE_ADDR 0x00U  /* 参数在 EEPROM 中的起始存放地址 */
#define AT24C02_WRITE_CYCLE_MS  6U     /* AT24C02 单字节擦写周期最大 5ms，留 1ms 余量 */

/* 默认运行参数（与状态机默认阈值对齐） */
#define DEFAULT_TEMP_LOW_C      24.0f
#define DEFAULT_TEMP_TARGET_C   26.0f
#define DEFAULT_TDS_CHANGE_PPM  400.0f
#define DEFAULT_CIRC_FLOW_LPM   0.7f
#define DEFAULT_LEVEL_FULL_CM   8.0f
#define DEFAULT_LEVEL_TARGET_CM 14.0f
#define DEFAULT_LEVEL_EMPTY_CM  25.0f
#define DEFAULT_SCHED1_ENABLED  1U
#define DEFAULT_SCHED1_HOUR     8U
#define DEFAULT_SCHED1_MIN      0U
#define DEFAULT_SCHED1_FEED_ML  10U
#define DEFAULT_SCHED2_HOUR     12U
#define DEFAULT_SCHED3_HOUR     18U

/* 标准 CRC16-MODBUS（多项式 0xA001，初值 0xFFFF） */
static uint16_t calc_crc16_modbus(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFU;
    size_t   i;
    uint8_t  bit;

    for (i = 0U; i < len; i++) {
        crc ^= (uint16_t)data[i];
        for (bit = 0U; bit < 8U; bit++) {
            if ((crc & 0x0001U) != 0U) {
                crc = (uint16_t)((crc >> 1U) ^ 0xA001U);
            } else {
                crc >>= 1U;
            }
        }
    }
    return crc;
}

/* 只对 crc16 字段之前的有效载荷字节计算校验和，避免结构体尾部对齐填充干扰 */
static uint16_t params_calc_crc(const system_params_t *p)
{
    return calc_crc16_modbus((const uint8_t *)p, offsetof(system_params_t, crc16));
}

/* 填入默认安全阈值 */
static void params_fill_defaults(system_params_t *out)
{
    memset(out, 0, sizeof(*out));
    out->temp_low_c      = DEFAULT_TEMP_LOW_C;
    out->temp_target_c   = DEFAULT_TEMP_TARGET_C;
    out->tds_change_ppm  = DEFAULT_TDS_CHANGE_PPM;
    out->circ_flow_lpm   = DEFAULT_CIRC_FLOW_LPM;
    out->level_full_cm   = DEFAULT_LEVEL_FULL_CM;
    out->level_target_cm = DEFAULT_LEVEL_TARGET_CM;
    out->level_empty_cm   = DEFAULT_LEVEL_EMPTY_CM;
    out->sched[0].enabled = DEFAULT_SCHED1_ENABLED;
    out->sched[0].hour    = DEFAULT_SCHED1_HOUR;
    out->sched[0].min     = DEFAULT_SCHED1_MIN;
    out->sched[0].feed_ml = DEFAULT_SCHED1_FEED_ML;
    out->sched[1].enabled = 0U;
    out->sched[1].hour    = DEFAULT_SCHED2_HOUR;
    out->sched[1].min     = 0U;
    out->sched[1].feed_ml = DEFAULT_SCHED1_FEED_ML;
    out->sched[2].enabled = 0U;
    out->sched[2].hour    = DEFAULT_SCHED3_HOUR;
    out->sched[2].min     = 0U;
    out->sched[2].feed_ml = DEFAULT_SCHED1_FEED_ML;
    out->crc16            = params_calc_crc(out);
}

/* 检查参数是否在合理物理范围内（防 NaN / 全 0 / 越界值） */
static bool params_are_valid(const system_params_t *p)
{
    if (!isfinite(p->temp_low_c) || !isfinite(p->temp_target_c) ||
        !isfinite(p->tds_change_ppm) || !isfinite(p->circ_flow_lpm) ||
        !isfinite(p->level_full_cm) || !isfinite(p->level_target_cm) ||
        !isfinite(p->level_empty_cm)) {
        return false;
    }
    if (p->temp_low_c < 10.0f || p->temp_low_c > 35.0f) {
        return false;
    }
    if (p->temp_target_c <= p->temp_low_c || p->temp_target_c > 40.0f) {
        return false;
    }
    if (p->tds_change_ppm < 50.0f || p->tds_change_ppm > 2000.0f) {
        return false;
    }
    /* 与成员 A 底层限幅对齐：385 泵安全闭环区间 0.4 ~ 1.0 L/min */
    if (p->circ_flow_lpm < 0.399f || p->circ_flow_lpm > 1.001f) {
        return false;
    }
    /* 避开 HC-SR04 2cm 盲区，满足 full < target < empty，且手动区间 full+1 < empty-1 */
    if (p->level_full_cm < 3.0f ||
        p->level_full_cm >= p->level_target_cm ||
        p->level_target_cm >= p->level_empty_cm ||
        p->level_full_cm + 1.0f >= p->level_empty_cm - 1.0f ||
        p->level_empty_cm > 100.0f) {
        return false;
    }
    for (uint8_t i = 0U; i < FEED_SCHED_SLOTS; i++) {
        if (p->sched[i].enabled > 1U || p->sched[i].hour > 23U ||
            p->sched[i].min > 59U || p->sched[i].feed_ml < 1U ||
            p->sched[i].feed_ml > 200U) {
            return false;
        }
    }
    return true;
}

/* 等待 AT24C02 完成单字节内部擦写（调度器运行中用 vTaskDelay 让出 CPU） */
static void eeprom_wait_write_cycle(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(AT24C02_WRITE_CYCLE_MS));
    } else {
        /* 调度器未启动前兜底粗延时 */
        volatile uint32_t cnt = 150000U;
        while (cnt > 0U) {
            cnt--;
        }
    }
}

void param_store_init(void)
{
    system_params_t p;

    si2c_init();
    (void)param_store_load(&p);
    printf("[PARAM] boot: T=%.1f/%.1fC L=%.1f/%.1f/%.1fcm TDS=%.0f flow=%.2f "
           "sched=1:%s(%02u:%02u,%umL) 2:%s(%02u:%02u,%umL) 3:%s(%02u:%02u,%umL)\r\n",
           (double)p.temp_low_c, (double)p.temp_target_c,
           (double)p.level_full_cm, (double)p.level_target_cm, (double)p.level_empty_cm,
           (double)p.tds_change_ppm, (double)p.circ_flow_lpm,
           p.sched[0].enabled ? "ON" : "OFF", (unsigned int)p.sched[0].hour,
           (unsigned int)p.sched[0].min, (unsigned int)p.sched[0].feed_ml,
           p.sched[1].enabled ? "ON" : "OFF", (unsigned int)p.sched[1].hour,
           (unsigned int)p.sched[1].min, (unsigned int)p.sched[1].feed_ml,
           p.sched[2].enabled ? "ON" : "OFF", (unsigned int)p.sched[2].hour,
           (unsigned int)p.sched[2].min, (unsigned int)p.sched[2].feed_ml);
}

app_err_t param_store_load(system_params_t *out)
{
    system_params_t raw;

    if (out == NULL) {
        return APP_ERR_INVALID_ARG;
    }

    memset(&raw, 0, sizeof(raw));
    if (si2c_mem_read_buf(AT24C02_DEV_ADDR_7BIT, AT24C02_PARAM_BASE_ADDR,
                          (uint8_t *)&raw, (uint16_t)sizeof(raw)) != 0U) {
        printf("[PARAM] EEPROM read failed, fallback to defaults\r\n");
        params_fill_defaults(out);
        return APP_FAIL;
    }

    if (raw.crc16 != params_calc_crc(&raw) || !params_are_valid(&raw)) {
        printf("[PARAM] CRC/range invalid, fallback to defaults\r\n");
        params_fill_defaults(out);
        return APP_FAIL;
    }

    *out = raw;
    return APP_OK;
}

app_err_t param_store_save(const system_params_t *params)
{
    system_params_t copy;
    const uint8_t  *bytes;
    uint16_t        i;

    if (params == NULL || !params_are_valid(params)) {
        return APP_ERR_INVALID_ARG;
    }

    /* 拷贝一份、补算 CRC16 后再逐字节写入（避开 AT24C02 8 字节页写回绕问题） */
    memset(&copy, 0, sizeof(copy));
    copy.temp_low_c      = params->temp_low_c;
    copy.temp_target_c   = params->temp_target_c;
    copy.tds_change_ppm  = params->tds_change_ppm;
    copy.circ_flow_lpm   = params->circ_flow_lpm;
    copy.level_full_cm   = params->level_full_cm;
    copy.level_target_cm = params->level_target_cm;
    copy.level_empty_cm  = params->level_empty_cm;
    memcpy(copy.sched, params->sched, sizeof(copy.sched));
    copy.crc16           = params_calc_crc(&copy);

    bytes = (const uint8_t *)&copy;
    for (i = 0U; i < (uint16_t)sizeof(copy); i++) {
        if (si2c_mem_write_byte(AT24C02_DEV_ADDR_7BIT,
                                (uint8_t)(AT24C02_PARAM_BASE_ADDR + i),
                                bytes[i]) != 0U) {
            printf("[PARAM] EEPROM write failed at offset %u\r\n", (unsigned int)i);
            return APP_FAIL;
        }
        eeprom_wait_write_cycle();
    }

    return APP_OK;
}
