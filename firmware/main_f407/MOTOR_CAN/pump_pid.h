#ifndef PUMP_PID_H
#define PUMP_PID_H

#include "motor_can_if.h"

/*
 * [成员 A 负责] 循环泵 PWM（TIM3_CH1 / PC6）与 50 ms 增量式流量 PID / 正弦造浪控制。
 */
void pump_pid_init(void);

#endif /* PUMP_PID_H */
