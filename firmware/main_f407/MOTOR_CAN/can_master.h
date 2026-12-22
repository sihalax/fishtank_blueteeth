#ifndef CAN_MASTER_H
#define CAN_MASTER_H

#include "can_protocol.h"
#include "motor_can_if.h"

/*
 * [成员 A 负责] 单板协调适配层（由 F407 本地 PE5 蠕动泵接管，不再使用 CAN 总线与 F103 从站）。
 * 向上完全兼容 IF/motor_can_if.h 冻结接口，成员 B/C 业务代码零改动。
 */

typedef struct {
    bool              online;         /* 本地蠕动泵驱动就绪状态（始终为 true） */
    can_doser_state_t state;          /* 本地 PE5 蠕动泵状态：IDLE/RUNNING/DONE/FAULT */
    uint8_t           progress_pct;   /* 投加进度 0 ~ 100% */
    uint16_t          dosed_tenth_ml; /* 已投加量（0.1 mL） */
    uint8_t           fault_code;     /* 故障码（0=正常） */
    uint32_t          rx_frame_cnt;   /* 兼容占位（单板模式为 0） */
    uint32_t          hb_rx_cnt;      /* 兼容占位（单板模式为 0） */
} can_master_doser_info_t;

/* 初始化本地 PE5 蠕动泵驱动 */
void can_master_init(void);

/* 紧急停止本地 PE5 蠕动泵 */
app_err_t can_master_send_estop(void);

/* 读取本地蠕动泵进度快照 */
void can_master_get_doser_info(can_master_doser_info_t *out);

#endif /* CAN_MASTER_H */
