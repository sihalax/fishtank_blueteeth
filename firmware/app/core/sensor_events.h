#ifndef SENSOR_EVENTS_H
#define SENSOR_EVENTS_H

#include <stdbool.h>

/*
 * 传感事件结构体定义（参考 GustavoPellanda/IOT_Fish_Tank 改造，保留阶段 1 全部事件类型）。
 * 阶段 2 新增：TDS、漏水、浮球低水位三类事件（由成员B 传感器驱动）。
 * 注：循环泵流量由成员A 通过 motor_can_if 轮询读取，不在此处；干转/离线走异步事件。
 */
typedef enum {
    SENSOR_EVENT_TEMPERATURE,
    SENSOR_EVENT_LEVEL,
    SENSOR_EVENT_LUMINOSITY,
    SENSOR_EVENT_TDS,
    SENSOR_EVENT_LEAK,
    SENSOR_EVENT_FLOAT_LOW
} sensor_event_type_t;

typedef struct {
    sensor_event_type_t type; /* 产生事件的传感器类型 */
    bool valid;               /* 本次采样是否通过校验与有效性检查 */
    union {
        float temperature_c;  /* 水温，单位：摄氏度 */
        float level_cm;       /* 传感器到水面距离，单位：cm（越大表示水位越低） */
        int   luminosity_raw; /* 光照原始 ADC 值（非关键传感） */
        float tds_ppm;        /* TDS 浓度，单位：ppm */
        bool  leak;           /* 漏水检测结果（true=漏水） */
        bool  float_low;      /* 浮球低水位开关结果（true=水位过低） */
    } value;
} sensor_event_t;

#endif /* SENSOR_EVENTS_H */
