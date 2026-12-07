#ifndef APP_LOG_H
#define APP_LOG_H

/*
 * 轻量日志宏（参考 GustavoPellanda/IOT_Fish_Tank 日志输出改造，支持在单测中关闭）。
 */
#ifdef APP_LOG_DISABLE
#define APP_LOG(...) ((void)0)
#else
#include <stdio.h>
#define APP_LOG(...) printf(__VA_ARGS__)
#endif

#endif /* APP_LOG_H */
