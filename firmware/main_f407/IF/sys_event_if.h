#ifndef SYS_EVENT_IF_H
#define SYS_EVENT_IF_H

#include "core/app_err.h"

/*
 * 成员 C 对外接口契约（冻结头文件，成员 C 在 SYS_UI/ 实现，成员 A 异步上报事件，main.c 启动任务）。
 */

typedef enum {
    ASYNC_EVENT_PUMP_DRY_RUN = 0,    /* 循环泵干转故障（高占空比无流量） */
    ASYNC_EVENT_DOSE_COMPLETED,      /* 步进蠕动泵定量投加完成 */
    ASYNC_EVENT_DOSE_FAULT,          /* 步进蠕动泵投加故障 */
    ASYNC_EVENT_CAN_MODULE_OFFLINE,  /* F103 扩展模块心跳超时离线 */
    ASYNC_EVENT_CAN_MODULE_ONLINE    /* F103 扩展模块重新上线 */
} sys_async_event_t;

/* 异步向控制任务投递电机/CAN 相关状态事件（可在 RTOS 任务中安全调用） */
app_err_t sys_post_async_event(sys_async_event_t event);

/* 创建传感、控制、诊断、CLI 及 LCD 显示等 FreeRTOS 应用任务 */
void sys_ui_start(void);

#endif /* SYS_EVENT_IF_H */
