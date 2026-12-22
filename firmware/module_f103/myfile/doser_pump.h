#ifndef DOSER_PUMP_H
#define DOSER_PUMP_H

#include <stdbool.h>
#include <stdint.h>

#include "can_protocol.h"

/*
 * [成员 A 负责] 卡默尔 12V 直流蠕动泵驱动（TIM2_CH1 / PA0，1 kHz PWM -> D4184 #4）。
 * 对外状态枚举与单位严格对齐 common/can_protocol.h，便于 M5 无缝接入 CAN 从站。
 */

/* 标定参数：巡航占空比 800‰ 下的实测流速（单位：0.1 mL/min，500 表示 50.0 mL/min）
 * 标定法：串口按 'c' 运行 15.0 秒测出水体积 V(mL)，填 DOSER_FLOW_TENTH_ML_PER_MIN = V * 40 */
#define DOSER_FLOW_TENTH_ML_PER_MIN  500U

/* 启动机械死区补偿时间（单位：ms，补偿软启斜坡与滚轮克服管壁摩擦的起步延迟） */
#define DOSER_DEADTIME_MS            80U

/* 错误码定义（与 CAN ACK / fault_code 对应，0 表示正常） */
#define DOSER_ERR_NONE               0U
#define DOSER_ERR_INVALID_ARG        1U
#define DOSER_ERR_BUSY               2U
#define DOSER_ERR_ESTOP              3U
#define DOSER_ERR_HEARTBEAT_TIMEOUT  4U
#define DOSER_ERR_RUN_TIMEOUT        5U

/* 蠕动泵实时状态快照（字段直接对齐 CAN 0x301 状态帧） */
typedef struct {
    can_doser_state_t state;           /* IDLE / RUNNING / DONE / FAULT */
    uint8_t           progress_pct;    /* 投加进度 0 ~ 100% */
    uint16_t          dosed_tenth_ml;  /* 本次已投加体积（0.1 mL） */
    uint16_t          target_tenth_ml; /* 本次目标体积（0.1 mL） */
    uint16_t          pwm_permille;    /* 当前 PWM 占空比（0 ~ 1000‰） */
    uint8_t           fault_code;      /* 故障码（0=正常） */
} doser_status_t;

/* 初始化 PA0 (TIM2_CH1) 为 1 kHz PWM，默认 0% 关断确保上电安全 */
void    doser_pump_init(void);

/* 启动定量投加（参数：volume_tenth_ml 单位 0.1 mL，100 = 10.0 mL；返回 0=成功） */
uint8_t doser_start_tenth_ml(uint16_t volume_tenth_ml);

/* 启动定时运行（用于 M4 排空灌管与 15 秒量筒标定，单位：ms；返回 0=成功） */
uint8_t doser_start_timed_ms(uint32_t duration_ms);

/* 正常停止当前投加并回到 IDLE */
void    doser_stop_normal(void);

/* 紧急停止：立即写硬件 CCR1=0 关断 PWM，置 FAULT 状态并记录故障码 */
void    doser_stop_emergency(uint8_t fault_code);

/* 非阻塞主循环轮询：推进软启斜坡、实时进度折算、到时瞬断与硬超时保护 */
void    doser_poll(void);

/* 获取当前蠕动泵状态快照 */
void    doser_get_status(doser_status_t *out);

#endif /* DOSER_PUMP_H */