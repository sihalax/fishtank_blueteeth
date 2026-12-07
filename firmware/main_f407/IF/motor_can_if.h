#ifndef MOTOR_CAN_IF_H
#define MOTOR_CAN_IF_H

#include <stdbool.h>
#include <stdint.h>

#include "core/app_err.h"

/*
 * 成员 A 对外接口契约（冻结头文件，成员 A 在 MOTOR_CAN/ 实现，成员 C 在 SYS_UI/ 调用）。
 */

typedef enum {
    CIRC_PUMP_MODE_OFF = 0,   /* 停止循环泵 */
    CIRC_PUMP_MODE_CONST,     /* 恒定流量 PID 闭环模式 */
    CIRC_PUMP_MODE_WAVE       /* 正弦波造浪 PID 闭环模式 */
} circ_pump_mode_t;

/* 初始化循环泵流量输入捕获、20 kHz PWM 输出、PID 任务及 CAN 主站通信 */
void motor_can_init(void);

/* 设置循环泵工作模式与目标流速（单位：L/min） */
void circ_pump_set_mode(circ_pump_mode_t mode, float target_lpm);

/* 配置正弦造浪参数：基准流速(L/min)、波动幅度(L/min)、周期(ms) */
void circ_pump_set_wave_params(float base_lpm, float amp_lpm, uint32_t period_ms);

/* 获取滤波后的当前循环泵实测流速（单位：L/min） */
float circ_pump_get_flow_lpm(void);

/* 获取当前循环泵 PWM 输出占空比千分比（0~1000） */
uint16_t circ_pump_get_pwm_permille(void);

/* 通过 CAN 向 F103 步进蠕动泵节点下发定量投加命令（单位：0.1 mL，如 100 = 10.0 mL） */
app_err_t can_master_start_dosing(uint16_t volume_tenth_ml);

/* 通过 CAN 向 F103 节点发送停止投加命令 */
app_err_t can_master_stop_dosing(void);

/* 查询 F103 扩展节点当前是否在线（未超过 500 ms 心跳超时） */
bool can_master_is_module_online(void);

#endif /* MOTOR_CAN_IF_H */
