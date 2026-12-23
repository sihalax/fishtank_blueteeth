#ifndef PUMP_PID_H
#define PUMP_PID_H

#include <stdbool.h>
#include <stdint.h>

#include "motor_can_if.h"

/*
 * [成员 A 负责] 循环泵 PWM（TIM3_CH1 / PC6，1 kHz）与 50 ms 增量式流量 PID / 正弦造浪 / 干转保护。
 */

/* 初始化流量计、TIM3_CH1 1 kHz PWM（默认 0% 关断）并创建 50 ms PID 控制任务 */
void             pump_pid_init(void);

/* 在线调整离散增量式 PID 增益（用于 M3 实水整定，参数为非负数） */
void             pump_pid_set_gains(float kp, float ki, float kd);

/* 查询当前工作模式（OFF / CONST / WAVE） */
circ_pump_mode_t pump_pid_get_mode(void);

/* 查询当前实时目标流速（单位：L/min；造浪模式下返回瞬时正弦设定值） */
float            pump_pid_get_target_lpm(void);

/* 查询是否触发了干转保护锁存（重新切入 CONST/WAVE 模式时自动清除） */
bool             pump_pid_is_dry_run_latched(void);

#endif /* PUMP_PID_H */
