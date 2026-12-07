#ifndef SENSOR_EVENTS_H
#define SENSOR_EVENTS_H

#include <stdbool.h>

/*
 * 传感事件结构体定义（参考 GustavoPellanda/IOT_Fish_Tank 改造，保留阶段 1 全部事件类型）。
 */
typedef enum {
    SENSOR_EVENT_TEMPERATURE,
    SENSOR_EVENT_LEVEL,
    SENSOR_EVENT_LUMINOSITY
} sensor_event_type_t;

typedef struct {
    sensor_event_type_t type; /* 产生事件的传感器类型 */
    bool valid;               /* 本次采样是否通过校验与有效性检查 */
    union {
        float temperature_c;  /* 水温，单位：摄氏度 */
        float level_cm;       /* 传感器到水面距离，单位：cm（越大表示水位越低） */
        int luminosity_raw;   /* 光照原始 ADC 值（非关键传感） */
    } value;
} sensor_event_t;

#endif /* SENSOR_EVENTS_H */
