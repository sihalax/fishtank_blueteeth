#ifndef CAN_PROTOCOL_H
#define CAN_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

/*
 * 分布式水族测控系统 CAN 2.0 协议定义（标准帧，250 kbit/s，两端共用只读契约）。
 * 物理层规范参考 OpenAQUA：总线两端各接 120 欧终端电阻，波特率 250 kbit/s。
 */

#define CAN_BAUDRATE_BPS             250000U
#define CAN_HEARTBEAT_PERIOD_MS      100U
#define CAN_HEARTBEAT_TIMEOUT_MS     500U

/* 节点 ID 分配 */
#define CAN_NODE_DOSER_F103          0x01U   /* 步进蠕动泵定量投加模块 */
#define CAN_NODE_FOC_KNOB            0x02U   /* 预留：FOC 力反馈旋钮交互终端（阶段 7） */

/* 标准帧 ID 分配（11-bit） */
#define CAN_ID_ESTOP                 0x080U  /* 主控 -> 全部节点：紧急停止 */
#define CAN_ID_MASTER_HB             0x100U  /* 主控 -> 全部节点：主控心跳 */
#define CAN_ID_CMD_BASE              0x200U  /* 主控 -> 指定节点：0x200 + node_id */
#define CAN_ID_ACK_BASE              0x280U  /* 节点 -> 主控：0x280 + node_id */
#define CAN_ID_STATUS_BASE           0x300U  /* 节点 -> 主控：0x300 + node_id */
#define CAN_ID_NODE_HB_BASE          0x700U  /* 节点 -> 主控：0x700 + node_id */

#define CAN_FRAME_ID_CMD(node_id)    ((uint16_t)(CAN_ID_CMD_BASE + (node_id)))
#define CAN_FRAME_ID_ACK(node_id)    ((uint16_t)(CAN_ID_ACK_BASE + (node_id)))
#define CAN_FRAME_ID_STATUS(node_id) ((uint16_t)(CAN_ID_STATUS_BASE + (node_id)))
#define CAN_FRAME_ID_HB(node_id)     ((uint16_t)(CAN_ID_NODE_HB_BASE + (node_id)))

typedef enum {
    CAN_CMD_DOSE_START = 1,  /* 启动定量投加，param16 = volume_tenth_ml（0.1 mL 为单位） */
    CAN_CMD_DOSE_STOP  = 2   /* 正常停止当前投加 */
} can_cmd_type_t;

typedef enum {
    CAN_DOSER_IDLE    = 0,
    CAN_DOSER_RUNNING = 1,
    CAN_DOSER_DONE    = 2,
    CAN_DOSER_FAULT   = 3
} can_doser_state_t;

/* 主控心跳帧载荷（8 字节，CAN_ID_MASTER_HB） */
typedef struct {
    uint8_t seq;             /* 递增心跳序号 */
    uint8_t system_state;    /* 当前主控 system_state_t 枚举值 */
    uint8_t flags;           /* 位标志预留（bit0: 维护模式，bit1: 故障锁存） */
    uint8_t reserved[5];
} can_master_hb_payload_t;

/* 主控下发命令帧载荷（8 字节，CAN_ID_CMD_BASE + node_id） */
typedef struct {
    uint8_t  cmd;             /* can_cmd_type_t */
    uint8_t  seq;             /* 命令序号，用于匹配 ACK */
    uint16_t volume_tenth_ml; /* 投加量，单位 0.1 mL（如 100 表示 10.0 mL，小端字节序） */
    uint8_t  reserved[4];
} can_cmd_payload_t;

/* 节点应答帧载荷（8 字节，CAN_ID_ACK_BASE + node_id） */
typedef struct {
    uint8_t seq;             /* 回显收到的命令序号 */
    uint8_t err_code;        /* 0 表示接收成功，非 0 为 app_err_t 错误码 */
    uint8_t reserved[6];
} can_ack_payload_t;

/* 节点周期状态帧载荷（8 字节，CAN_ID_STATUS_BASE + node_id） */
typedef struct {
    uint8_t  doser_state;    /* can_doser_state_t */
    uint8_t  progress_pct;   /* 投加进度 0~100 */
    uint16_t dosed_tenth_ml; /* 本次累计已投加量（0.1 mL，小端字节序） */
    uint8_t  fault_code;     /* 故障码，0 为正常 */
    uint8_t  reserved[3];
} can_status_payload_t;

/* 节点心跳帧载荷（8 字节，CAN_ID_NODE_HB_BASE + node_id） */
typedef struct {
    uint8_t seq;             /* 递增心跳序号 */
    uint8_t node_state;      /* can_doser_state_t */
    uint8_t fault_code;      /* 当前故障码 */
    uint8_t reserved[5];
} can_node_hb_payload_t;

#endif /* CAN_PROTOCOL_H */
