#ifndef SENSORS_ACT_IF_H
#define SENSORS_ACT_IF_H

#include <stdbool.h>

#include "core/app_err.h"
#include "core/state_machine.h"

/*
 * 成员 B 对外接口契约（冻结头文件，成员 B 在 SENSORS_ACT/ 实现，成员 C 在 SYS_UI/ 调用）。
 */

/* 初始化所有环境传感器（DWT、DS18B20、HC-SR04、TDS、浮球、漏水）及开关执行器（默认全关） */
void sensors_act_init(void);

/* 启动 DS18B20 温度转换（非阻塞：发送跳过 ROM + 启动转换命令后立即返回） */
app_err_t sensor_temp_request(void);

/* 读取上一次启动的 DS18B20 温度转换结果（含 CRC8 校验与 85°C 上电默认值过滤） */
app_err_t sensor_temp_read_c(float *out_c);

/* 触发并读取 HC-SR04 超声波水面距离（单位：cm，输入捕获 + 中值滤波） */
app_err_t sensor_level_read_cm(float *out_cm);

/* 读取 TDS 浓度（单位：ppm，传入当前水温做 25°C 温度补偿） */
app_err_t sensor_tds_read_ppm(float temp_c, float *out_ppm);

/* 读取漏水检测状态（true 表示检测到漏水，需外接 1 MΩ 上拉） */
bool sensor_is_leaking(void);

/* 读取硬件浮球低水位开关状态（true 表示水位过低） */
bool sensor_is_float_low(void);

/* 控制进水泵或排水泵开关（与 state_machine_port_t::set_pump 签名兼容） */
app_err_t actuator_set_pump(pump_id_t pump, bool enabled);

/* 控制 12 V 加热片继电器开关（与 state_machine_port_t::set_heater 签名兼容） */
app_err_t actuator_set_heater(bool enabled);

#endif /* SENSORS_ACT_IF_H */
