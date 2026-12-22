#ifndef DOSER_LOCAL_H
#define DOSER_LOCAL_H

#include <stdbool.h>
#include <stdint.h>

#include "can_protocol.h"
#include "core/app_err.h"

/*
 * [成员 A 负责] 卡默尔 12V 直流蠕动泵 F407 本地直驱模块（PE5 / TIM9_CH1, 1 kHz PWM -> D4184 #4）。
 * 单板化合并后直接由 F407 控制，不再经过 F103 与 CAN2 总线。
 */

/* 标定参数：巡航占空比 800‰ 下的实测流速（单位：0.1 mL/min，500 表示 50.0 mL/min）
 * 标定法：控制台发送 dose cal（运行 15.0 秒）测出水体积 V(mL)，填入 DOSER_FLOW_TENTH_ML_PER_MIN = V * 40 */
#define DOSER_FLOW_TENTH_ML_PER_MIN  500U

/* 启动机械死区补偿时间（单位：ms，补偿软启斜坡与滚轮克服管壁摩擦的起步延迟） */
#define DOSER_DEADTIME_MS            80U

/* 巡航占空比与软启时间（800‰ 兼顾稳定流速与小剂量重复性；100 ms 软启抑制电流冲击） */
#define DOSER_CRUISE_PWM_PERMILLE    800U
#define DOSER_SOFT_START_MS          100U

/* 安全物理上限：单次最大投加 200.0 mL（2000），单次最长允许运行 180 秒 */
#define DOSER_MAX_VOLUME_TENTH_ML    2000U
#define DOSER_MAX_RUN_MS             180000U

/* 故障码定义（0 表示正常） */
#define DOSER_ERR_NONE               0U
#define DOSER_ERR_INVALID_ARG        1U
#define DOSER_ERR_BUSY               2U
#define DOSER_ERR_ESTOP              3U
#define DOSER_ERR_RUN_TIMEOUT        5U

/* 本地蠕动泵实时状态快照 */
typedef struct {
    can_doser_state_t state;           /* IDLE / RUNNING / DONE / FAULT */
    uint8_t           progress_pct;    /* 投加进度 0 ~ 100% */
    uint16_t          dosed_tenth_ml;  /* 本次已投加体积（0.1 mL） */
    uint16_t          target_tenth_ml; /* 本次目标体积（0.1 mL） */
    uint16_t          pwm_permille;    /* 当前 PWM 占空比（0 ~ 1000‰） */
    uint8_t           fault_code;      /* 故障码（0=正常） */
} doser_local_status_t;

/* 初始化 PE5 (TIM9_CH1) 1 kHz PWM（默认 0% 关断）并启动本地投加监控任务 */
void doser_local_init(void);

/* 启动定量投加（volume_tenth_ml 单位 0.1 mL，例如 100 = 10.0 mL） */
app_err_t doser_local_start_tenth_ml(uint16_t volume_tenth_ml);

/* 启动定时运行（用于排空灌管 dose prime 5s / 量筒标定 dose cal 15s） */
app_err_t doser_local_start_timed_ms(uint32_t duration_ms);

/* 正常停止当前投加并回到 IDLE */
void doser_local_stop_normal(void);

/* 紧急停止：立即写硬件 TIM9 CCR1=0 关断 PWM，置 FAULT 状态并记录故障码 */
void doser_local_stop_emergency(uint8_t fault_code);

/* 查询当前蠕动泵是否正在运行 */
bool doser_local_is_running(void);

/* 读取当前蠕动泵状态快照 */
void doser_local_get_status(doser_local_status_t *out);

#endif /* DOSER_LOCAL_H */
