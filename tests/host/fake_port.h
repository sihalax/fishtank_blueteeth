#ifndef FAKE_PORT_H
#define FAKE_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/state_machine.h"

/*
 * 主机单元测试用模拟硬件与假时钟端口（参考 GustavoPellanda/IOT_Fish_Tank 的 fake_actuators 重写）。
 */

#define FAKE_ACTUATOR_COMMAND_CAPACITY 64U

typedef enum {
    FAKE_ACTUATOR_FILL_PUMP,
    FAKE_ACTUATOR_DRAIN_PUMP,
    FAKE_ACTUATOR_HEATER,
    FAKE_ACTUATOR_COUNT
} fake_actuator_id_t;

typedef struct {
    fake_actuator_id_t actuator;
    bool enabled;
} fake_actuator_command_t;

typedef struct {
    bool fill_enabled;
    bool drain_enabled;
    bool heater_enabled;
    bool conflicting_outputs_seen; /* 记录任意时刻是否曾发生互斥执行器同时开启 */
    bool command_log_overflow;
    size_t command_count;
    fake_actuator_command_t commands[FAKE_ACTUATOR_COMMAND_CAPACITY];
} fake_port_state_t;

void fake_port_reset(void);
const fake_port_state_t *fake_port_get_state(void);
void fake_port_fail_next(fake_actuator_id_t actuator, app_err_t error);

void fake_clock_set(uint32_t now_ms);
void fake_clock_advance(uint32_t delta_ms);

const state_machine_port_t *fake_port_get(void);

#endif /* FAKE_PORT_H */
