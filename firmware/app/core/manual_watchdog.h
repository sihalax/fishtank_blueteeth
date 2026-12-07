#ifndef MANUAL_WATCHDOG_H
#define MANUAL_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>

/*
 * 手动模式保活看门狗（纯 C，独立于状态机，用于修复原项目手动模式断连不停泵的缺陷）。
 * 控制任务在 MANUAL 状态下每次收到手动指令/心跳时喂狗，超时则主动下发退出手动模式命令。
 */
typedef struct {
    uint32_t last_ms;    /* 上一次喂狗时间戳（ms） */
    uint32_t timeout_ms; /* 超时阈值（ms） */
    bool armed;          /* 是否已启用监视 */
} manual_watchdog_t;

/* 初始化并配置超时阈值，初始处于未启用状态 */
void manual_watchdog_init(manual_watchdog_t *wd, uint32_t timeout_ms);

/* 喂狗并启用监视 */
void manual_watchdog_kick(manual_watchdog_t *wd, uint32_t now_ms);

/* 停止监视（退出 MANUAL 时调用） */
void manual_watchdog_disarm(manual_watchdog_t *wd);

/* 判断是否超时（无符号差值比较，支持 32 位回绕） */
bool manual_watchdog_expired(const manual_watchdog_t *wd, uint32_t now_ms);

#endif /* MANUAL_WATCHDOG_H */
