#ifndef CAN_MASTER_H
#define CAN_MASTER_H

#include "motor_can_if.h"

/*
 * [成员 A 负责] F407 CAN 2.0 主站驱动（板载 TJA1042，250 kbit/s）。
 */
void can_master_init(void);

#endif /* CAN_MASTER_H */
