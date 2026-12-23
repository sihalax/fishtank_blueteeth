#ifndef CONTROL_TASK_H
#define CONTROL_TASK_H

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"
#include "semphr.h"

#include "core/state_machine.h"
#include "motor_can_if.h"
#include "sys_event_if.h"

/*
 * 心跳 bit：每个常驻任务一位，谁活着谁就把自己的位点亮。
 * diag_task 每 1 秒读一次这张"打卡板"，发现某位没亮就说明那个任务卡死/挂了。
 */
#define HEARTBEAT_CONTROL  (1U << 0)  /* 控制任务，每 100ms 打一次卡 */
#define HEARTBEAT_SENSOR   (1U << 1)  /* 传感任务，每 1000ms 打一次卡 */
#define HEARTBEAT_CLI      (1U << 2)  /* 命令行任务，每 500ms 打一次卡 */
#define HEARTBEAT_DIAG     (1U << 3)  /* 诊断任务，每 1000ms 打一次卡（自己也查） */
#define HEARTBEAT_LCD      (1U << 4)  /* 显示任务，每 300ms 打一次卡 */
#define HEARTBEAT_ALL      (HEARTBEAT_CONTROL | HEARTBEAT_SENSOR | HEARTBEAT_CLI | HEARTBEAT_DIAG | HEARTBEAT_LCD)

/*
 * 队列深度：队列最多能积压几条没被处理的事件。
 * 8 条 = 约缓冲 8 个采样周期，正常够用；满了投递方会收到"投递失败"。
 */
#define SENSOR_QUEUE_LEN   8U  /* 传感事件队列深度 */
#define COMMAND_QUEUE_LEN  8U  /* 控制命令队列深度 */
#define ASYNC_QUEUE_LEN    8U  /* 异步事件队列深度 */
#define UART_LINE_QUEUE_LEN 4U /* 串口行队列深度（完整命令行） */
#define UART_LINE_MAX       64U /* 单行命令最大字节数 */

/*
 * 任务优先级（FreeRTOS 里数字越大优先级越高）与栈大小（单位：字，不是字节）。
 * 控制任务优先级最高——状态机决策要最快执行；
 * LCD 优先级最低——刷屏最不着急。
 * 栈是保守初值，跑起来后看栈水位（uxTaskGetStackHighWaterMark）再收缩。
 */
#define INIT_TASK_PRIO     4U   /* 启动初始化任务优先级：最高，建完所有任务后自毁 */
#define INIT_TASK_STACK    256U /* 启动任务栈（自毁后由空闲任务回收） */
#define CONTROL_TASK_PRIO  3U   /* 控制任务优先级：常驻最高 */
#define CONTROL_TASK_STACK 512U /* 控制任务栈：装状态机 + 快照 + 局部变量 */
#define SENSOR_TASK_PRIO   2U   /* 传感任务优先级 */
#define SENSOR_TASK_STACK  256U /* 传感任务栈 */
#define CLI_TASK_PRIO      2U   /* 命令行任务优先级 */
#define CLI_TASK_STACK     256U /* 命令行任务栈 */
#define DIAG_TASK_PRIO     2U   /* 诊断任务优先级 */
#define DIAG_TASK_STACK    256U /* 诊断任务栈 */
#define LCD_TASK_PRIO      1U   /* 显示任务优先级：最低 */
#define LCD_TASK_STACK     256U /* 显示任务栈 */

/* 共享句柄（control_task.c 定义，其他任务文件引用） */
extern QueueHandle_t      xSensorQueue;
extern QueueHandle_t      xCommandQueue;
extern QueueHandle_t      xAsyncQueue;
extern QueueHandle_t      xUartLineQueue;
extern EventGroupHandle_t xHeartbeatGroup;
extern SemaphoreHandle_t  xStatusMutex;

/* 5 个常驻任务句柄（供 diag_task 查询各任务栈高水位） */
extern TaskHandle_t xControlTaskHandle;
extern TaskHandle_t xSensorTaskHandle;
extern TaskHandle_t xCliTaskHandle;
extern TaskHandle_t xDiagTaskHandle;
extern TaskHandle_t xLcdTaskHandle;

/*
 * 状态快照：control_task 每 100ms 发布一次，供 LCD/CLI 无锁读取最新状态。
 * 字段与 state_machine_t 一一对应，LCD/CLI 只读这份拷贝，不直接摸状态机内部。
 */
typedef struct {
    system_state_t       state;                   /* 状态机当前处于哪个状态 */
    float                temperature_c;           /* 最近一次水温（°C） */
    float                level_cm;                /* 最近一次液面距离（cm，越大水位越低） */
    float                tds_ppm;                 /* 最近一次 TDS 浓度（ppm） */
    float                tds_high_ppm;            /* 当前生效的 TDS 换水阈值（ppm） */
    bool                 leak;                    /* 是否漏水（实时值） */
    bool                 leak_latched;            /* 漏水锁存（需探针干燥 + ack 解锁） */
    bool                 float_low;               /* 浮球是否触发低水位 */
    bool                 fill_enabled;            /* 进水泵当前是否开着 */
    bool                 drain_enabled;           /* 排水泵当前是否开着 */
    bool                 heater_enabled;          /* 加热器当前是否开着 */
    bool                 pump_dry_run;            /* 循环泵是否干转过 */
    bool                 module_offline;          /* F103 扩展节点是否离线 */
    bool                 operation_timed_out;     /* 当前操作是否超时 */
    water_change_phase_t water_change_phase;      /* 换水进行到哪一步（先排水后补水） */
    uint16_t             feeding_volume_tenth_ml; /* 本次喂食投加量（0.1mL） */
    uint8_t              rtc_hour;                /* RTC 当前小时（0~23） */
    uint8_t              rtc_min;                 /* RTC 当前分钟（0~59） */
    uint8_t              rtc_sec;                 /* RTC 当前秒（0~59） */
    bool                 sched_enabled;           /* 每日定时投喂开关 */
    uint8_t              sched_hour;              /* 每日定时投喂小时 */
    uint8_t              sched_min;               /* 每日定时投喂分钟 */
    uint8_t              sched_feed_ml;           /* 每日定时投喂量（mL） */
} status_snapshot_t;

/*
 * [成员 C 负责] 核心控制任务：消费传感队列与命令队列驱动状态机，并发布互斥锁保护的状态快照。
 */
void control_task_init(void);

/* 读取最新状态快照（互斥锁保护，LCD/CLI 任务可安全调用） */
app_err_t control_task_get_snapshot(status_snapshot_t *out);

/* 设置循环泵期望模式与参数（供 CLI wave 调用；ERROR/MAINTENANCE/FEEDING 下拒绝开启） */
app_err_t control_task_set_circ_config(circ_pump_mode_t mode,
                                       float base_lpm,
                                       float amp_lpm,
                                       uint32_t period_ms);

/* 热更新每日定时投喂配置（供 CLI sched 命令调用，互斥锁保护） */
app_err_t control_task_set_schedule(bool enabled,
                                    uint8_t hour,
                                    uint8_t min,
                                    uint8_t feed_ml);

#endif /* CONTROL_TASK_H */
