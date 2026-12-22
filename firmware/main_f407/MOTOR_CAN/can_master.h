#ifndef CAN_MASTER_H
#define CAN_MASTER_H

#include "motor_can_if.h"

/*
 * [成员 A 负责] F407 CAN2 主站驱动（PB12 RX / PB13 TX，板载 SIT1042AQT/3，250 kbit/s）。
 * M1 阶段置 1 启用片内回环自测；M5 双机联调时改为 0 切回正常总线模式。
 */
#define CAN_MASTER_USE_LOOPBACK  1U

/* 初始化 CAN2 外设、过滤器 14、RX0 中断与 FreeRTOS 接收队列 */
void can_master_init(void);

/* M1 单板内部回环自测：发送 0x201 命令帧并校验回环接收的 8 字节完全一致 */
app_err_t can_master_loopback_self_test(void);

#endif /* CAN_MASTER_H */
