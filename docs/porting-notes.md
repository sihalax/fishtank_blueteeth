# 状态机移植与改造说明（Porting Notes）

本文档记录 `firmware/app/core/` 从参考仓库 `reference/IOT_Fish_Tank` 移植为平台无关纯 C 代码并完成主机单元测试的关键改动对照。

## 1. 核心架构与接口对照

| 项目 | 参考原做法（`IOT_Fish_Tank`） | 本复现做法（`firmware/app/core`） | 修改原因 |
|---|---|---|---|
| **错误码** | 依赖 `esp_err.h`（`ESP_OK` / `ESP_FAIL` / `ESP_ERR_*`） | 自建 [app_err.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/app/core/app_err.h) 定义 `app_err_t` 与 `app_err_to_str()` | 脱离 ESP-IDF SDK，使核心逻辑在 STM32 标准库与 PC 主机上完全一致 |
| **时间单位与回绕** | 使用 `int64_t` 微秒（`esp_timer_get_time()`）及 `operation_started_us`；含 `if (now_us < started_us) return ESP_ERR_INVALID_ARG;` | 改用 `uint32_t` 毫秒及 `operation_started_ms`；超时采用无符号减法 `(uint32_t)(now_ms - started_ms) >= timeout_ms`，删除“倒退返回错误”分支 | STM32F407 + FreeRTOS 系统节拍为 32 位毫秒，约 49.7 天会回绕；无符号差值比较可天然免疫回绕 |
| **平台注入** | `state_machine.c` 直接 `#include` 并调用 `pumps_set_state()`、`heater_set_enabled()`、`esp_timer_get_time()`，单测靠链接期替换函数实现 | 通过 `state_machine_port_t` 结构体（`set_pump`、`set_heater`、`now_ms`）在 `state_machine_init()` 注入回调 | 主控固件与 PC 单元测试共用同一份纯 C 状态机，消除链接期符号替换耦合与平台头文件依赖 |
| **日志输出** | 直接调用 `printf(...)` | 使用 `APP_LOG(...)` 宏（[app_log.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/app/core/app_log.h)），单测目标定义 `APP_LOG_DISABLE` 屏蔽输出 | 避免 `-Werror` 下跨平台格式符告警，并支持板级后续重定向至串口 DMA |
| **传感事件** | `sensor_events.h`（温度/液位/光照） | 阶段 1 保留相同事件字段与 `union` 布局 | 保证原 55 条测试用例能够一一对照复现 |
| **超时恢复（检错改进 A）** | `operation_timed_out` 锁存后仅能通过重启/重新 `init` 清除 | 新增 `CONTROL_COMMAND_ACK_FAULT` 命令，在拦截 `ERROR` 状态的守卫之前处理：无 `actuator_fault` 且存在超时锁存时清除锁存并重新评估错误态 | 修复原项目“超时后只能整机断电重启”的工程缺陷，匹配后续按键长按确认报警需求 |
| **手动模式断连（检错改进 B）** | Web 断开后手动水泵不会停止，只能等 5 分钟超时 | 新增独立纯 C 模块 [manual_watchdog.c](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/app/core/manual_watchdog.c)（`armed` / `last_ms` / `timeout_ms`，无符号差值判别） | 修复原项目手动断连不安全问题，同时保持 `state_machine` 原有手动模式行为不变，不破坏原用例 |
| **单测运行环境** | PlatformIO Unity，需烧录到 ESP32 通过串口跑 | CMake + TDM-GCC + Unity v2.6.1 在 PC 端原生运行（`64 Tests 0 Failures`） | 硬件未到位即可先验证控制核心，编译运行仅需 0.02 秒 |

---

## 2. 被修改或替换的原测试用例清单

原 `reference/IOT_Fish_Tank/test/test_state_machine/test_state_machine.c` 共 55 条用例（原 README 写为 25 条，系文档未更新）。移植中对以下用例做了对应调整，其余用例保持输入、预期输出和 `float` 边界（如 `25.0f` / `14.0f` / `8.0f` / `24.0f` / `26.0f`）完全一致：

1. **全量符号与常量映射**：全部 55 条用例中的 `ESP_OK` / `ESP_FAIL` / `ESP_ERR_*` 改为 `APP_*`；结构体字段 `operation_started_us` 改为 `operation_started_ms`；微秒常量除以 1000 转为毫秒（`300000000LL` → `300000U`，`3600000000LL` → `3600000U`，`7200000000LL` → `7200000U`）。
2. **`test_initialization_disables_actuators`**：原直接调用 `pumps_set_state` / `heater_set_enabled`，改为通过 `fake_port_get()->set_pump` / `set_heater` 置位后再验证 `state_machine_init(&machine, fake_port_get())` 清零。
3. **`test_null_arguments_return_invalid_arg`**：适配新函数签名 `state_machine_init(m, port)`，并新增 `port == NULL` 与 `port->now_ms == NULL` 返回 `APP_ERR_INVALID_ARG` 的断言。
4. **`test_new_operation_gets_a_fresh_start_time`**：原调用 `esp_timer_get_time()` 读取真实硬件时间，改为 `fake_clock_set(123456U)` 后断言 `machine.operation_started_ms == 123456U`。
5. **`test_sensor_events_do_not_extend_operation_timeout` & `test_manual_updates_do_not_extend_timeout`**：显式加入 `fake_clock_advance(...)` 推进假时钟，真正验证重复事件发生时 `operation_started_ms` 保持不变。
6. **`test_invalid_operation_check_times_do_not_change_outputs`（唯一改变语义的用例）**：原用例测试传入 `-1` 与 `started_us - 1` 时返回 `ESP_ERR_INVALID_ARG`；在 32 位无符号毫秒计数器方案下负数与回绕均合法且允许跨越 `0xFFFFFFFF`，故按改造设计替换为 **`test_timeout_is_wraparound_safe`**，专门验证起始时间戳设在 `0xFFFFF000U` 跨越回绕点时，边界前 `3600000 - 1` ms 不超时、到达 `3600000` ms 准确超时。

### 新增测试用例（共 +9 条，总计 64 条）
- **故障确认（4 条）**：`test_ack_fault_clears_timeout_latch_and_returns_idle`、`test_ack_fault_rejected_while_actuator_fault_pending`、`test_ack_fault_rejected_when_no_timeout_fault`、`test_ack_fault_waits_for_sensor_recovery_if_sensor_invalid`
- **手动模式保活看门狗（5 条）**：`test_manual_watchdog_not_expired_when_disarmed`、`test_manual_watchdog_not_expired_before_deadline`、`test_manual_watchdog_expires_at_deadline`、`test_manual_watchdog_is_wraparound_safe`、`test_manual_watchdog_disarm_stops_expiration`
