#include "core/manual_watchdog.h"

#include <stddef.h>

/*
 * 手动模式保活看门狗实现（纯 C，32 位毫秒回绕安全）。
 */
void manual_watchdog_init(manual_watchdog_t *wd, uint32_t timeout_ms)
{
    if (wd == NULL) {
        return;
    }
    wd->last_ms = 0U;
    wd->timeout_ms = timeout_ms;
    wd->armed = false;
}

void manual_watchdog_kick(manual_watchdog_t *wd, uint32_t now_ms)
{
    if (wd == NULL) {
        return;
    }
    wd->last_ms = now_ms;
    wd->armed = true;
}

void manual_watchdog_disarm(manual_watchdog_t *wd)
{
    if (wd == NULL) {
        return;
    }
    wd->armed = false;
}

bool manual_watchdog_expired(const manual_watchdog_t *wd, uint32_t now_ms)
{
    if (wd == NULL || !wd->armed || wd->timeout_ms == 0U) {
        return false;
    }
    return (uint32_t)(now_ms - wd->last_ms) >= wd->timeout_ms;
}
