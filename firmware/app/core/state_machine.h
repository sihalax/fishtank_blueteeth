#ifndef STATE_MACHINE_H
#define STATE_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/app_err.h"
#include "core/sensor_events.h"
#include "sys_event_if.h"

/*
 * 鱼缸核心控制有限状态机（参考 GustavoPellanda/IOT_Fish_Tank 重写为平台无关纯 C）。
 * 通过 state_machine_port_t 注入执行器输出和毫秒时钟，支持主机单元测试与目标板共用。
 */

typedef enum {
    SYSTEM_STATE_IDLE,       //待机
    SYSTEM_STATE_FILLING,    //补水
    SYSTEM_STATE_DRAINING,   //排水
    SYSTEM_STATE_HEATING,    //加热
    SYSTEM_STATE_MANUAL,     //手动
    SYSTEM_STATE_ERROR,      //故障
    SYSTEM_STATE_WATER_CHANGE,  // ← 新加换水
    SYSTEM_STATE_FEEDING,       // ← 新加喂食
    SYSTEM_STATE_MAINTENANCE    // ← 新加维修
} system_state_t; 


typedef enum {
    MANUAL_PUMP_OFF,
    MANUAL_PUMP_FILL,
    MANUAL_PUMP_DRAIN
} manual_pump_state_t;

typedef enum {
    WATER_CHANGE_PHASE_DRAIN,
    WATER_CHANGE_PHASE_FILL
} water_change_phase_t;

typedef enum {
    CONTROL_COMMAND_SET_MANUAL_MODE,
    CONTROL_COMMAND_SET_PUMP_STATE,
    CONTROL_COMMAND_ACK_FAULT,
    CONTROL_COMMAND_SET_MAINTENANCE_MODE,
    CONTROL_COMMAND_START_FEEDING,
    CONTROL_COMMAND_SET_THRESHOLDS
} control_command_type_t;

/* 运行时可配置控制阈值（支持串口动态调整与 AT24C02 掉电保存） */
typedef struct {
    float level_full_cm;    /* 自动满缸距离（cm，越小水越深；手动上限自动取 +1cm） */
    float level_target_cm;  /* 自动补/排水目标距离（cm） */
    float level_empty_cm;   /* 自动空缸距离（cm，越大水越浅；手动/换水下限自动取 -1cm） */
    float temp_low_c;       /* 触发加热低温阈值（°C） */
    float temp_target_c;    /* 停止加热目标温度（°C） */
    float tds_high_ppm;     /* 触发换水 TDS 阈值（ppm） */
} state_machine_thresholds_t;

typedef struct {
    control_command_type_t type; /* 请求类型：模式切换 / 控泵 / 消警 / 喂食 / 更新阈值 */
    manual_pump_state_t pump;    /* 仅当设置手动水泵时有效 */
    bool enabled;                /* 目标开关状态 */
    uint16_t volume_tenth_ml;    /* 投加量（0.1mL），仅 START_FEEDING 有效 */
    state_machine_thresholds_t thresholds; /* 仅 SET_THRESHOLDS 有效 */
} control_command_t;

typedef enum {
    PUMP_FILL,
    PUMP_DRAIN
} pump_id_t;

typedef struct {
    app_err_t (*set_pump)(pump_id_t pump, bool enabled); /* 控制进水或排水泵 */
    app_err_t (*set_heater)(bool enabled);               /* 控制加热器 */
    uint32_t  (*now_ms)(void);                           /* 单调毫秒时钟，允许 32 位回绕 */
} state_machine_port_t;

typedef struct {
    const state_machine_port_t *port; /* 外部注入的硬件与时钟接口 */
    system_state_t state;             /* 当前运行状态 */
    float temperature_c;              /* 最近一次有效水温（°C） */
    float level_cm;                   /* 最近一次有效液位距离（cm） */
    int luminosity_raw;               /* 最近一次有效光照 ADC 值 */

    bool temperature_received;        /* 是否至少收到过一次水温事件 */
    bool level_received;              /* 是否至少收到过一次液位事件 */
    bool luminosity_received;         /* 是否至少收到过一次光照事件 */

    bool temperature_valid;           /* 最近一次水温事件是否有效 */
    bool level_valid;                 /* 最近一次液位事件是否有效 */
    bool luminosity_valid;            /* 最近一次光照事件是否有效 */
    float tds_ppm;                    /* 最近一次有效 TDS 浓度（ppm） */
    bool leak;                        /* 最近一次漏水检测结果 */
    bool float_low;                   /* 最近一次浮球低水位结果 */

    bool tds_received;                /* 是否至少收到过一次 TDS 事件 */
    bool leak_received;               /* 是否至少收到过一次漏水事件 */
    bool float_low_received;          /* 是否至少收到过一次浮球事件 */
    bool tds_valid;                   /* 最近一次 TDS 读数有效性 */
    bool leak_valid;                  /* 最近一次漏水读数有效性 */
    bool float_low_valid;             /* 最近一次浮球读数有效性 */
    bool actuator_fault;              /* 执行器故障标志，待成功关断后清除 */
    uint16_t feeding_volume_tenth_ml; /* 当前喂食投加量（0.1mL） */
    water_change_phase_t water_change_phase; /* 换水当前阶段：先排水后补水 */
    bool pump_dry_run;                /* 循环泵干转故障标志（A 异步上报） */
    bool module_offline;              /* 扩展节点离线标志（A 异步上报） */
    bool leak_latched;                /* 漏水锁存标志，需探针干燥并人工确认后清除 */
    uint32_t operation_started_ms;    /* 当前受监督操作的起始时间戳（ms） */
    bool operation_timed_out;         /* 操作超时锁存标志，需初始化或人工确认清除 */
    manual_pump_state_t manual_pump;  /* MANUAL 模式下当前请求的水泵 */
    bool fill_enabled;                /* 最近一次成功下发的进水泵状态 */
    bool drain_enabled;               /* 最近一次成功下发的排水泵状态 */
    bool heater_enabled;              /* 最近一次成功下发的加热器状态 */
    state_machine_thresholds_t thresholds; /* 当前生效的液位/温度/TDS 阈值 */
} state_machine_t;

/* 初始化状态机上下文并关闭全部执行器输出 */
app_err_t state_machine_init(
    state_machine_t *machine,
    const state_machine_port_t *port
);

/* 处理单个传感器事件并驱动状态转换与输出更新 */
app_err_t state_machine_process_sensor_event(
    state_machine_t *machine,
    const sensor_event_t *event
);

/* 校验并执行控制命令（模式切换、手动水泵、故障确认、喂食） */
app_err_t state_machine_process_command(
    state_machine_t *machine,
    const control_command_t *command
);

/* 处理成员A 异步上报事件（投加完成/故障、干转、节点离线等） */
app_err_t state_machine_process_async_event(
    state_machine_t *machine,
    sys_async_event_t event
);

/* 当存在执行器关断失败时，重试关闭全部输出 */
app_err_t state_machine_retry_shutdown(
    state_machine_t *machine
);

/* 检查当前正在执行的操作是否超时（采用无符号差值，32 位毫秒回绕安全） */
app_err_t state_machine_check_operation_timeout(
    state_machine_t *machine,
    uint32_t now_ms
);

/* 更新运行时液位/温度/TDS 阈值（带边界合法性校验，非法值直接拒绝） */
app_err_t state_machine_set_thresholds(
    state_machine_t *machine,
    const state_machine_thresholds_t *thresholds
);

/* 清除循环泵干转故障标志（检测到恢复流量后由控制任务调用；若无其他故障则退出 ERROR） */
app_err_t state_machine_clear_pump_dry_run(
    state_machine_t *machine
);

/* 获取状态枚举对应的可读文本 */
const char *state_machine_state_to_string(
    system_state_t state
);

#endif /* STATE_MACHINE_H */
