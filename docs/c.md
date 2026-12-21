# 成员C 任务方案（个人版）

> 适用范围：智能鱼缸课设，STM32F407 + FreeRTOS + CAN 分布式方案
> 本版已与 `docs/team-division.md`、`docs/porting-notes.md` 及仓库冻结接口头文件对齐。

---

## 0. 我的定位（一句话）

我是**应用层 + 调度层**：站在成员A（电机/CAN）和成员B（传感器/开关）之上，负责"大脑"——收集情报、做决策、下命令、给人看、出故障会自救。**我的代码里不出现 GPIO / TIM / ADC / CAN / PID 寄存器。**

---

## 1. 与团队方案的对齐结论

本版修正后与团队方案**完全一致，无额外功能删减**：

| 事项 | 结论 |
|---|---|
| 单测用例数 | **85+**（团队冻结的验收指标；现状已 86 条，已达标） |
| W25Q128 | 团队方案本来就没有，只保留 AT24C02 存参数 |
| LCD | 团队方案本来就是"只读显示"（脏比对局部刷新），无交互，照做即可 |
| AT24C02 参数存储 | 保留，**执行顺序放最后**，时间不够可砍（唯一排期优先级调整） |

**最终存储结论**：只用板载 **AT24C02（EEPROM）** 存参数（目标温度、TDS 换水阈值、造浪流速等，不到 50 字节）。

---

## 2. 我的职责与技术栈

### 2.1 职责三块

1. **纯C状态机 + PC 单测**（核心，先做）
2. **FreeRTOS 任务编排**（调度）
3. **人机交互 + 可靠性**（CLI / LCD 显示 / 参数保存 / 看门狗）

### 2.2 技术栈

| 类 | 具体内容 |
|---|---|
| C 语言 | C99：`stdint.h`、`stdbool.h`、`//` 注释、指定初始化器 |
| 测试 | Unity 2.6.1 + CMake + TDM-GCC + Mock 注入 |
| RTOS | FreeRTOS：任务 / 队列 / 互斥量 / 事件组 / `vTaskDelayUntil` / 栈水位 |
| 串口 | USART1 命令行 CLI（接收用 DMA+IDLE） |
| 显示 | NT35510 LCD 显示任务（照野火例程改，脏比对局部刷新） |
| 存储 | AT24C02 EEPROM（I2C），存阈值参数，CRC16 + 默认回退 |
| 可靠性 | IWDG 独立看门狗 |

---

## 3. 任务模块清单

**我的独占目录**（与 team-division.md 一致）：

```
firmware/
├── app/core/            # 平台无关纯C：状态机、错误码、手动看门狗
└── main_f407/SYS_UI/    # 调度与交互（含 sys_ui_start 入口）
tests/host/              # PC 端 Unity 单测
docs/                    # 文档（我负责维护 c.md）
```

**接口头文件位置**（只读，冻结于 `firmware/main_f407/IF/`）：`sensors_act_if.h`、`motor_can_if.h`、`sys_event_if.h`；另有成员A独占的 `common/can_protocol.h`（我不碰）。

| 模块 | 文件 | 干什么 |
|---|---|---|
| 纯C状态机 | `app/core/state_machine.c/h` | 已纯C化+port注入；**我需补 3 新状态 + 4 类故障** |
| 错误码 | `app/core/app_err.c/h` | 已就绪，替代 `esp_err_t` |
| 手动看门狗 | `app/core/manual_watchdog.c/h` | 已就绪，手动模式 15s 无指令自动退出 |
| 任务入口 | `SYS_UI/` 中的 `sys_ui_start()` | main.c 调用，创建我的全部任务 |
| 传感任务 | `SYS_UI/sensor_tasks.c/h` | `vTaskDelayUntil` 调 sensors_act_if，投队列，统计丢包 |
| 控制任务 | `SYS_UI/control_task.c/h` | 消费传感/命令/异步事件 → 驱动状态机 → 调 motor_can_if |
| 诊断任务 | `SYS_UI/diag_task.c/h` | EventGroup 汇总心跳喂 IWDG，输出栈高水位 |
| 串口CLI | `SYS_UI/cli_task.c/h` | USART1：status / mode / pump / feed / wave / ack / set |
| LCD显示 | `SYS_UI/ui_lcd_task.c/h` | 每300ms读快照，显示水温/液位/TDS/流速/状态/告警码 |
| 参数保存 | `SYS_UI/param_store.c/h` | AT24C02 存阈值，CRC16 + 损坏回退默认值 |
| 单测 | `tests/host/` | Unity + fake_port + CMake，已 64 条，扩到 85+ |

### 3.1 状态机现状与待补内容

**现状（已就绪，不用重做）**：`state_machine.c` 已完成平台无关改造，`state_machine_port_t` 函数指针注入（`set_pump` / `set_heater` / `now_ms`）、`uint32` 毫秒无符号差值防回绕、`CONTROL_COMMAND_ACK_FAULT` 故障确认命令都已实现，64 条测试通过。

**我待补的内容（以下已在 3.2 节全部完成 ✅）**：

- **新状态（3 个）**：
  - `WATER_CHANGE`：TDS 超标，先排水到下限 → 补水到目标
  - `FEEDING`：暂停循环泵 → CAN 定量投加 → 延时恢复
  - `MAINTENANCE`：维护时暂停所有输出
- **新故障（4 类）**：漏水锁存、浮球低水位、循环泵干转、扩展节点离线。
- **传感事件扩展**：`sensor_events.h` 目前只有温度/液位/光照，需加 TDS、流量、漏水、浮球。

### 3.2 状态机扩展实施记录（实时）

**总进度**：单测用例 64 → 86，目标 85+（已达标）。

| 步骤 | 内容 | 状态 | 累计用例 |
|---|---|---|---|
| ① 扩传感事件 | TDS / 漏水 / 浮球低水位 | ✅ 完成 | 64 |
| ② 扩状态枚举 | WATER_CHANGE / FEEDING / MAINTENANCE | ✅ 完成 | 64 |
| ③-1 MAINTENANCE | 逻辑 + 测试 | ✅ 完成 | 69 |
| ③-2 FEEDING | 逻辑 + 测试 | ✅ 完成 | 76 |
| ③-3 WATER_CHANGE | 逻辑 + 测试 | ✅ 完成 | 82 |
| ④ 4 类故障 | 干转 / 节点离线/上线 | ✅ 完成 | 86 |

**已调整项**：流量计事件已删除——YF-S401 由成员A `circ_pump_get_flow_lpm()` 轮询读取，不走传感器事件队列，故不设 `SENSOR_EVENT_FLOW`。

#### ① 传感事件扩展（已完）

- **计划**：`sensor_events.h` 增加 TDS、漏水、浮球低水位 3 个事件。
- **实施**：
  - `sensor_events.h`：枚举加 `SENSOR_EVENT_TDS / SENSOR_EVENT_LEAK / SENSOR_EVENT_FLOAT_LOW`，union 加 `tds_ppm / leak / float_low`；
  - `state_machine_t`：加 9 个字段（3 个值 + 3 个 `_received` + 3 个 `_valid`）；
  - `update_sensor_context()`：加 3 个 case，仅有效读数覆盖历史值、保留最后一次有效值。

#### ② 新增 3 个状态（已完）

- **计划**：状态机由 6 状态扩到 9 状态。
- **实施**：`system_state_t` 加 `WATER_CHANGE / FEEDING / MAINTENANCE`；`evaluate_state()` 加 3 case；`state_machine_state_to_string()` 加 3 词条；新增 3 个占位 handler。

#### ③-1 MAINTENANCE（已完）

- **计划**：维护模式，进入即全关输出、不响应传感器，退出回 IDLE。
- **实施**：命令枚举加 `CONTROL_COMMAND_SET_MAINTENANCE_MODE`；`process_command()` 加进/退处理（重复进/退幂等）；handler 空逻辑，全关由 `apply_outputs_for_state()` 的 default 分支实现。
- **测试（5 条）**：进入停输出 / 退出回 IDLE / 维护中传感器不响应 / 重复进幂等 / 不在维护时退无害。

#### ③-2 FEEDING（已完）

- **计划**：喂食 = 暂停循环泵 → CAN 定量投加 → 完成/故障/超时收敛；投加与停泵留给第 2 周 control_task 调 `motor_can_if` 执行，状态机只做"状态+事件+超时"决策。
- **实施**：
  - 数据层：命令加 `CONTROL_COMMAND_START_FEEDING`；`control_command_t` 加 `volume_tenth_ml`；`state_machine_t` 加 `feeding_volume_tenth_ml`；声明 `state_machine_process_async_event()`。
  - 逻辑层：`FEEDING_TIMEOUT_MS=60s`；`set_state()` 记开始时间；`check_operation_timeout()` 加 case；`process_command()` 加校验+处理（量为 0 拒绝、已喂食幂等、记量、进状态）；`handle_feeding_state()` 填关键传感器故障→ERROR、否则等待；新增 `state_machine_process_async_event()`：`DOSE_COMPLETED`→IDLE、`DOSE_FAULT`→ERROR。
- **测试（7 条）**：进喂食记量 / 量为 0 拒绝 / 重复进幂等 / 完成回 IDLE / 故障进 ERROR / 超时进 ERROR / 错态事件无害。

#### ③-3 WATER_CHANGE（已完）

- **计划**：TDS 超标 → 先排水到接近空缸（24cm）→ 补水到目标（14cm）→ 回 IDLE；两阶段共用 10 分钟超时。
- **实施**：
  - 数据层：加 `water_change_phase_t { DRAIN, FILL }` 枚举；`state_machine_t` 加 `water_change_phase` 字段。
  - 逻辑层（7 处）：
    1. 宏 `TDS_HIGH_PPM=400`、`WATER_CHANGE_DRAIN_TARGET_CM=24`、`WATER_CHANGE_TIMEOUT_MS=600000`；
    2. `init()` 重置 `water_change_phase=DRAIN`；
    3. `handle_idle_state()` 加 TDS 超标触发（优先级：液位 > TDS > 温度）；
    4. `handle_water_change_state()` 填两阶段：DRAIN 排到 24 → 切 FILL；FILL 补到 14 → 回 IDLE；
    5. `set_state()` 记时条件加 WATER_CHANGE；
    6. `check_operation_timeout()` 加 case；
    7. `apply_outputs_for_state()` 加 case（DRAIN 开排水泵 / FILL 开进水泵）。
- **测试（6 条）**：TDS 超标触发（排水泵开）/ 排水到位转补水（进水泵开）/ 补水完成回 IDLE / 传感器故障进 ERROR / 超时进 ERROR / TDS 正常不触发。

#### ④ 异步故障事件（干转 / 节点离线·上线）（已完）

- **计划**：状态机补 3 个异步事件 case，新增 2 个故障标志字段；节点离线时退回 IDLE 并拒绝投料。
- **实施**：
  - 数据层：`state_machine_t` 加 `pump_dry_run`（干转发生过）、`module_offline`（节点当前离线）两个标志；
  - `init()` 重置两个标志为 `false`；
  - `process_async_event()` 补 3 个 case：`PUMP_DRY_RUN` 置标志并进 ERROR 关全部输出；`CAN_MODULE_OFFLINE` 置标志并切回 IDLE；`CAN_MODULE_ONLINE` 清离线标志；
  - `process_command()` 的 `START_FEEDING` 加离线拦截：节点离线时日志报错并返回 `APP_ERR_INVALID_STATE`，保持 IDLE。
- **测试（4 条）**：干转进 ERROR 关输出 / 离线拉回 IDLE / 上线清标志 / 离线时投料被拒。

### 3.3 状态机全景与验收（供实验报告 / 组员对齐）

**9 状态转换总表**：

| 状态 | 进入条件 | 输出 | 退出 |
|---|---|---|---|
| IDLE | 初始 / 各状态收敛 | 全关 | 按优先级：水位 → TDS → 温度 |
| FILLING | 水位距离 > 25cm | 进水泵 | 补到 14cm → IDLE |
| DRAINING | 水位距离 < 8cm | 排水泵 | 排到 14cm → IDLE |
| HEATING | 水温 < 24℃ | 加热器 | 到 26℃ → IDLE |
| WATER_CHANGE | TDS > 400ppm | 先排水泵、后进水泵 | 换完 → IDLE |
| FEEDING | 喂食命令 | 全关（等投加事件） | 完成→IDLE / 故障→ERROR |
| MAINTENANCE | 维护命令 | 全关 | 退出命令 → IDLE |
| MANUAL | 手动命令 | 手动泵 | 退出 → IDLE |
| ERROR | 故障 / 超时 | 全关 | 条件清除 → IDLE |

**关键阈值汇总**：

| 宏 | 值 | 含义 |
|---|---|---|
| LEVEL_EMPTY / FULL / TARGET | 25 / 8 / 14 cm | 自动空缸 / 满缸 / 目标液位 |
| MANUAL_LEVEL_EMPTY / FULL | 24 / 9 cm | 手动排/补水边界（距自动线各缩 1cm，防切回自动抵消） |
| TEMPERATURE_LOW / TARGET | 24 / 26 ℃ | 触发 / 停止加热 |
| TDS_HIGH_PPM | 400 | 触发换水 |
| WATER_CHANGE_DRAIN_TARGET_CM | 24 | 换水排水终点 |
| FILLING / DRAINING_TIMEOUT_MS | 300000 | 补水 / 排水 5 分钟 |
| HEATING_TIMEOUT_MS | 3600000 | 加热 60 分钟 |
| FEEDING_TIMEOUT_MS | 60000 | 喂食 60 秒 |
| WATER_CHANGE_TIMEOUT_MS | 600000 | 换水 10 分钟 |

**验收结果**：

- 环境：PC + Unity + `fake_port`（假硬件 / 假时钟）+ gcc `-std=c99 -Wall -Wextra -Werror`
- 结果：**96 Tests 0 Failures 0 Ignored**
- 覆盖：自动滞回 / 安全联锁 / 执行器互斥 / 超时回绕 / 故障确认 / 3 新状态 / 4 类异步故障

**关键设计决策（报告"为什么"素材）**：

1. 状态机只做"状态 + 事件 + 超时"决策，投加/停循环泵动作留给第 2 周 control_task 调 `motor_can_if`，保持纯 C 可在 PC 单测。
2. 手动模式不开放加热（防干烧安全设计）。
3. 流量计由 A 轮询读取，不走事件队列，故无 `FLOW` 事件。
4. 节点离线 → 拉回 IDLE 并拒绝投料；干转 → 进 ERROR 关泵。
5. 超时比较用 `(uint32_t)(now - start)` 无符号差值，32 位毫秒回绕安全。
6. 手动模式不接入 15s `manual_watchdog`（串口手敲命令无周期心跳，防架空 5 分钟超时；纯 C 模块与单测保留），改由 **5 分钟单次开泵超时 + 独立水位边界 `9~24cm`** 兜底，撞界停泵留在 `MANUAL` 且切回自动不抵消。
7. 漏水最高优先级锁存（任意状态触发即进 `ERROR` 全关输出，需探针干燥 + `ack` 解锁）；浮球低水位作软件防干烧冗余（立即断加热、阻止进 `HEATING`，但不拦补水）。

### 3.4 RTOS 任务编排实施计划（7 步）

**架构**：5 常驻任务 + 3 队列 + 1 事件组 + 1 互斥量。

```
传感器(B) ──▶ sensor_task ──传感队列──▶ ┌──────────────┐
串口命令 ──▶ cli_task   ──命令队列──▶ │ control_task  │──▶ motor_can_if(A)
异步事件(A) ─────────────────异步队列▶ │  (唯一调状态机)│
                                       └──────┬───────┘
                ┌─────────────┐  心跳快照  │
                │  diag_task  │◀──EventGroup─┤
                │ (IWDG喂狗)   │             │
                └─────────────┘      ┌──────▼───────┐
                                     │ ui_lcd_task  │
                                     └──────────────┘
```

**核心原则**：状态机只在 `control_task` 被调用（单线程无锁）；其余任务通过队列/事件组与它通信。

| 步 | 内容 | 改哪些文件 | 验收 |
|---|---|---|---|
| 1 | 通信基础设施 + 5 任务骨架 | control_task.h/.c、sensor/cli/diag/lcd 四个 .c | ✅ 已写（待 Keil 合流验证） |
| 2 | control_task 对接状态机（核心） | control_task.c | ✅ 已写（待 Keil 合流验证） |
| 3 | sensor_task 采样投队列 | sensor_tasks.c | ✅ 已写（待 Keil 合流验证） |
| 4 | cli_task 命令解析 | cli_task.c | ✅ 已写（待 Keil 合流验证） |
| 5 | diag_task + IWDG 喂狗 | diag_task.c 等 | ✅ 已写（待 Keil 合流验证） |
| 6 | ui_lcd_task 显示（第 3 周） | ui_lcd_task.c | ✅ 已写（待合流点亮） |
| 7 | param_store AT24C02（第 3 周，可砍） | param_store.c / BSP/si2c.c / cli_task.c | ✅ 已写（待 Keil 合流验证） |

**队列 / 心跳 / 任务参数（第 1 步已落地）**：

| 对象 | 元素类型 | 深度 |
|---|---|---|
| xSensorQueue | sensor_event_t | 8 |
| xCommandQueue | control_command_t | 8 |
| xAsyncQueue | sys_async_event_t | 8 |

| 任务 | 优先级 | 栈(words) | 心跳周期 |
|---|---|---|---|
| control_task | 3 | 512 | 100ms |
| sensor_task | 2 | 256 | 1000ms |
| cli_task | 2 | 256 | 500ms |
| diag_task | 2 | 256 | 1000ms |
| ui_lcd_task | 1 | 256 | 300ms |

**执行铁律**：
1. 先跑通第 2 步（状态机上板），关键路径，其余是搬运；
2. 第 1~5 步属第 2 周（纯 PC 写代码），第 6~7 步属第 3 周（写好后周末合入）；
3. 每个 init 只负责建任务 + 打心跳，业务逻辑严格后置到对应步骤；
4. 全局状态快照（xStatusMutex 保护）第 2 步由 control_task 发布，LCD/CLI 读它，不直接碰状态机；
5. main.c 的 `sys_ui_start()` 调用留到合流时最后加（USER 目录非独占）。

#### RTOS 实施记录（实时）

**总进度**：7 步全部代码已写完（7/7 ✅）；待 Keil 合流编译与上板验证。

**第 1 步：通信基础设施 + 5 任务骨架（✅ 已写）**

- 落地文件：`control_task.h/.c`、`sensor_tasks.c`、`cli_task.c`、`diag_task.c`、`ui_lcd_task.c`（共 6 个）。
- 内容：3 队列（`xSensorQueue/xCommandQueue/xAsyncQueue`，深度 8）+ 1 事件组（`xHeartbeatGroup`）+ 1 互斥量（`xStatusMutex`）；5 个任务骨架（空循环 + 心跳）。
- `sys_ui_start()` 采用一次性启动任务模式：仅创建最高优先级（4）的 `app_init_task`，调度器启动后依次完成 `param_store_init` → `sensors_act_init` → `motor_can_init` → 建队列/事件组/互斥量（含判空保护）→ 建 5 个常驻任务 → `vTaskDelete(NULL)` 自毁回收栈。

**第 2 步：control_task 对接状态机（✅ 已写，核心路径）**

- 改的文件：`control_task.c`、`control_task.h`（只改这 2 个，不碰 `.uvprojx`、不新建文件）。
- 新增内容：
  1. **状态机实例 + 端口注入**：`g_machine` + `g_port`，把状态机的「开泵/开加热」接到成员 B 的 `actuator_set_pump/actuator_set_heater`，「时钟」接到 FreeRTOS `xTaskGetTickCount() * portTICK_PERIOD_MS`（本项目 `configTICK_RATE_HZ=1000`，即 1 tick = 1ms）。
  2. **主循环 100ms 一个周期**：`vTaskDelayUntil` 保证节奏不漂移，每周期依次：清空三队列喂状态机 → `check_operation_timeout` 检查超时 → `publish_snapshot` 发布快照 → 打 control 心跳。
  3. **3 个 drain 函数**：`drain_sensor_queue/drain_command_queue/drain_async_queue`，非阻塞（第 3 参数 `0`）while 循环，把队列积压事件全部喂给 `state_machine_process_*`。
  4. **状态快照**：`status_snapshot_t`（14 字段，与 `state_machine_t` 一一对应）+ `publish_snapshot()` + `control_task_get_snapshot()`，用 `xStatusMutex` 保护，LCD/CLI 只读快照、不直接摸状态机。
  5. **关键参数注释**：心跳 bit、队列深度、任务优先级/栈、`portTICK_PERIOD_MS`、100ms 控制周期、10ms 锁等待超时、非阻塞 `0` 等，全部补了中文注释。
  6. **FEEDING 边沿联动**：`handle_state_transition()` 对比 `prev_state` 与当前状态，刚进 `FEEDING` 停循环泵并调 `can_master_start_dosing()`（失败立即触发 `ASYNC_EVENT_DOSE_FAULT`）；离开 `FEEDING` 回 `IDLE` 恢复循环泵，异常退出调 `can_master_stop_dosing()`；进 `ERROR`/`MAINTENANCE` 兜底停循环泵。
- 数据流：`xSensorQueue` ← 第 3 步 sensor_task 采样；`xCommandQueue` ← 第 4 步 cli_task 解析；`xAsyncQueue` ← A 层 `sys_post_async_event()`（已通）。
- 验证：**gcc 无法编译检查**（工程 FreeRTOS 只有 RVDS/Keil 移植，`portmacro.h` 用 ARMCC 专属内联汇编 `__asm{...}`），板级代码须 Keil 合流验证；PC 端 86 条单测独立运行、不受影响。

**第 3 步：sensor_task 采样投队列（✅ 已写）**

- 改的文件：`sensor_tasks.c`、`sensor_tasks.h`、`control_task.c`（调用改为 `sensor_tasks_init()`）。
- 内容：
  1. 采样 5 路（温度/液位/TDS/漏水/浮球），构造 `sensor_event_t` 投全局 `xSensorQueue`；
  2. 温度用「上一轮 read + 本轮 request」流水线（DS18B20 转换 750ms）；
  3. 采样周期 1000ms（改掉原 500ms，心跳同步 1000ms）；
  4. `post_event()` 非阻塞投递，队列满 `s_sensor_dropped` 丢包计数。
- 设计决策：sensor_task **不用** `pvParameters` 传队列，改用 `extern xSensorQueue` 全局句柄，与 diag/cli/lcd 三个任务保持一致（消除第 1 步遗留的"只有 sensor 传参"不一致）。

**第 4 步：cli_task 命令解析（✅ 已写）**

- 改的文件：`cli_task.c`、`control_task.h/.c`（不改冻结接口 `sys_event_if.h`）。
- 内容：
  1. cli_task 从串口行队列 `xUartLineQueue` 阻塞取行（500ms 超时打心跳），解析后投 `xCommandQueue`；
  2. 命令：`status`（读快照打印）/ `mode auto|manual|maint` / `pump fill|drain on|off` / `feed <ml>`（ml×10 转 0.1mL）/ `ack` / `set`（占位）/ `wave`（占位）；
  3. `mode auto` 读快照判断当前在手动还是维护，发对应退出命令；
  4. `cli_task.c` 内部提供 `static void cli_uart_line_cb(const char *line)`（先拷入定长缓冲区防越界，内部自动区分中断/任务上下文投队列），合流后注册给 BSP，不向冻结接口暴露。
- **串口接收缺口**：CLI 只写"字符串解析"，USART1 字节接收（中断/DMA）由 BSP 层补，见 3.5 节。

**第 5 步：diag_task + IWDG 喂狗 + 栈高水位（✅ 已写）**

- 改的文件：`diag_task.c`、`control_task.h/.c`、`sensor_tasks.c`、`cli_task.c`、`ui_lcd_task.c`。
- 内容：
  1. **IWDG 看门狗**：LSI 32kHz / 64 分频（500Hz）、重载 2000 → 标称超时 4s；调度器启动后开启；启动时检测 `RCC_FLAG_IWDGRST` 识别看门狗复位并清标志；
  2. **心跳全齐喂狗**：每 1s 自打卡 `HEARTBEAT_DIAG` 后检查 `HEARTBEAT_ALL`，5 位全齐才喂狗并清位；缺位时不喂狗也不清位并打印缺失掩码（相位差下秒补齐，真死循环约 4s 硬件复位）；
  3. **栈高水位监控**：保存 5 个任务 `TaskHandle_t`，每 10s 打印各任务 `uxTaskGetStackHighWaterMark()`（剩余最小字数）及 `xPortGetFreeHeapSize()`。

**第 6 步：ui_lcd_task NT35510 看板显示（✅ 已写）**

- 改的文件：`ui_lcd_task.c`。
- 内容：
  1. **480×800 竖屏看板（Font16x32）**：标题栏 + 分割线（开机画一次）+ 8 行动态数据（状态/水温/液位/TDS/流速/执行器开关/CAN 在线/告警码）；
  2. **行缓存脏比对局部刷新**：静态数组缓存每行 28 字符定宽文本与字色，每 300ms 读快照 + `motor_can_if`，仅内容或颜色变化时重画该行，定宽补空格防残影且零闪烁；
  3. **硬件解耦开关 `LCD_HW_ENABLE`**：默认 `0`（不改 `.uvprojx` 即可编译），合流拷入野火 `bsp_nt35510_lcd.c/.h`、`fonts.c/.h`（去 SPI Flash 依赖）与 `stm32f4xx_fsmc.c` 后改 `1` 点亮。

**第 7 步：param_store AT24C02 参数存储 + 软件 I2C + CLI `set`（✅ 已写）**

- 改的文件：`BSP/si2c.h/.c`、`SYS_UI/param_store.c`、`SYS_UI/cli_task.c`。
- 内容：
  1. **BSP 软件模拟 I2C（`BSP/si2c.h/.c`）**：`PB8(SCL)` / `PB9(SDA)` 开漏上拉（全程不切方向），`DWT->CYCCNT` 5µs 可调延时（不关中断、不清零计数器）；提供五件套 + 通用 8 位地址读写；
  2. **AT24C02 存储（`param_store.c`）**：零寄存器，调用 `si2c.h` 逐字节写入（每字节 `vTaskDelay(6ms)` 让出 CPU，避开 8 字节跨页回绕）；`CRC16-MODBUS`（对 `offsetof(..., crc16)` 有效载荷计算）+ 物理范围检查，损坏/空片自动回退默认值；
  3. **CLI `set` 接通（`cli_task.c`）**：支持 `set show / tds / temp / level <full> <tgt> <empty> / flow`，实时写入 AT24C02 并通过 `CONTROL_COMMAND_SET_THRESHOLDS` 热更新状态机（开机自动加载，手动/换水界限自动按 `full+1 / empty-1` 联动）。
  4. **合流提醒**：Keil 工程 `FishTank.uvprojx` 的 `BSP` 组需新增 `si2c.c`。

### 3.5 对其他成员的新增要求（待三人同步）

1. **串口接收缺口（重要，采用回调注册解耦）**：`bsp_uart.c` 目前只有发送（printf 重定向），接收空白。CLI 已写好解析，需组员补 **USART1 接收（中断 RXNE 或 DMA+IDLE）**，并在 `bsp_uart.h/.c` 提供回调注册接口（避免 BSP 反向依赖应用层，也无需改动冻结接口 `IF/sys_event_if.h`）：
   - `typedef void (*uart_line_cb_t)(const char *line);`
   - `void bsp_uart_set_line_callback(uart_line_cb_t cb);`
   - 串口攒满一行（去掉 `\r`/`\n`、以 `\0` 结尾）后调用已注册的回调；成员 C 在 `cli_task_init()` 中把内部函数 `cli_uart_line_cb` 注册进去（ISR 中调用安全）。
2. **`wave <lpm>` 语义待定**：暂为占位（`wave: TODO`），造浪/恒流语义待团队讨论后实现。

---

## 4. 底层接口（已冻结，以仓库 `firmware/main_f407/IF/` 为准）

### 4.1 成员B 提供 → 我调用 `sensors_act_if.h`

```c
void      sensors_act_init(void);
app_err_t sensor_temp_request(void);              // 触发一次温度转换（非阻塞）
app_err_t sensor_temp_read_c(float *out_c);       // 读上次转换结果
app_err_t sensor_level_read_cm(float *out_cm);    // 读液位距离 cm
app_err_t sensor_tds_read_ppm(float temp_c, float *out_ppm);  // 读TDS（含温补）
bool      sensor_is_leaking(void);                // 漏水
bool      sensor_is_float_low(void);              // 浮球低水位
app_err_t actuator_set_pump(pump_id_t pump, bool enabled);    // 进/排水泵
app_err_t actuator_set_heater(bool enabled);      // 加热
```

> `pump_id_t`（`PUMP_FILL` / `PUMP_DRAIN`）定义在 `app/core/state_machine.h`，不是这里。

### 4.2 成员A 提供 → 我调用 `motor_can_if.h`

```c
typedef enum { CIRC_PUMP_MODE_OFF, CIRC_PUMP_MODE_CONST, CIRC_PUMP_MODE_WAVE } circ_pump_mode_t;

void      motor_can_init(void);
void      circ_pump_set_mode(circ_pump_mode_t mode, float target_lpm);      // 停/恒流/造浪
void      circ_pump_set_wave_params(float base_lpm, float amp_lpm, uint32_t period_ms);
float     circ_pump_get_flow_lpm(void);           // 读流量 L/min
uint16_t  circ_pump_get_pwm_permille(void);       // 读 PWM 占空比千分比
app_err_t can_master_start_dosing(uint16_t volume_tenth_ml);  // 定量投加，单位 0.1mL（100=10.0mL）
app_err_t can_master_stop_dosing(void);           // 停止投加
bool      can_master_is_module_online(void);      // 模块在线?
```

### 4.3 我提供 → 成员A 上报事件 `sys_event_if.h`

```c
typedef enum {
    ASYNC_EVENT_PUMP_DRY_RUN = 0,   /* 循环泵干转 */
    ASYNC_EVENT_DOSE_COMPLETED,     /* 投加完成 */
    ASYNC_EVENT_DOSE_FAULT,         /* 投加故障 */
    ASYNC_EVENT_CAN_MODULE_OFFLINE, /* 扩展节点离线 */
    ASYNC_EVENT_CAN_MODULE_ONLINE   /* 扩展节点上线 */
} sys_async_event_t;

app_err_t sys_post_async_event(sys_async_event_t event);  // A 异步上报给我
void      sys_ui_start(void);                            // main.c 调用，启动我的全部任务
```

**记忆口诀**：前两个接口是我"伸手要"，第三个是 A"塞给我"，`sys_ui_start()` 是 main.c 拉我起来的开关。

---

## 5. 准备工作（开工前确认）

1. 本地跑通单测：在 `E:\FISH\tests\host` 下依次 `cmake -S . -B build` → `cmake --build build` → `ctest --test-dir build`，确认 64 条全绿。
2. 确认 Keil MDK5 / ARMCC5 打开 `--c99`（默认 C90 会报错）。
3. 熟读 `docs/team-division.md`（分工与验收）和 `docs/porting-notes.md`（移植对照）。
4. 接口已冻结在 `firmware/main_f407/IF/`，新增函数必须三人同步确认。

---

## 6. 4 周工作计划

| 周 | 我做什么 | 交付物 |
|---|---|---|
| 第1周 | 纯PC：扩状态机 3 新状态 + 4 故障 → 用例 64 → 85+ 全绿；写 RTOS/CLI 代码骨架 | ctest 85+ 全绿截图 |
| 第2周 | B 周五交 F407，我周末合入 B 驱动，跑通 FreeRTOS+状态机+CLI+看门狗 | **保底线达成** |
| 第3周 | PC 写 LCD 显示页 + AT24C02 存取，周末合入 | 屏显示不闪烁 |
| 第4周 | 8 项故障注入测试 + 一镜到底录屏 | 报告"RTOS/状态机/单测"章 |

### 6.1 顺序铁律

**先扩状态机 → 单测全绿 → 才上板写任务。** 反了会拿驱动 bug 去"修"状态机，两边一起烂。

---

## 7. 验收指标（我的三把尺子）

1. PC 端 `ctest` ≥85 项用例 0 失败
2. 串口 CLI 所有指令通过；LCD 刷新无闪烁
3. 任一任务注入死循环，IWDG 按期触发复位

---

## 8. 易错点提醒

- FreeRTOS 中断优先级数值 ≥ `configMAX_SYSCALL_INTERRUPT_PRIORITY`(5) 才能调 `FromISR` API（新手 HardFault 第一原因）
- 栈先开大再按水位收缩，太小会 HardFault
- 32 位 tick 回绕：用 `(uint32_t)(now - start)` 无符号差值比较，禁止 `now < start` 判断
- DS18B20 过滤上电默认 85.0℃；HC-SR04/流量计是 5V，必须接 FT 引脚
