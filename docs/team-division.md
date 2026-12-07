# 三人小组零交叉分工与 4 周实施手册

本项目面向 3 人并行协作、4 周交付（2026-12-07 至 2027-01-04）。采用**“物理目录隔离 + 开发板错峰持有 + 冻结接口契约”**原则，确保三位成员互不阻塞、互不修改同一文件，仅通过 4 个只读接口头文件对接。

---

## 1. 零交叉目录所有权与 Git 协作规范

| 成员 | 独占代码目录（仅自己可修改） | 实现的冻结接口 | 对外调用的接口（只读） |
|---|---|---|---|
| **成员 A**（电机闭环与 CAN 子系统） | `common/`、`firmware/module_f103/`、`firmware/main_f407/MOTOR_CAN/` | [motor_can_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/motor_can_if.h)、[can_protocol.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/common/can_protocol.h) | [sys_event_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/sys_event_if.h) |
| **成员 B**（传感器、开关执行器与水路硬件） | `firmware/main_f407/SENSORS_ACT/` | [sensors_act_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/sensors_act_if.h) | — |
| **成员 C**（RTOS 架构、纯 C 状态机单测与交互） | `firmware/app/core/`、`tests/host/`、`firmware/main_f407/SYS_UI/`、`docs/` | [sys_event_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/sys_event_if.h) | [motor_can_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/motor_can_if.h)、[sensors_act_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/sensors_act_if.h) |

### 协作铁律
1. **禁止跨区改文件**：所有模块 `.c/.h` 已预先登记在 [FishTank.uvprojx](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/MDK/FishTank.uvprojx) 并带有可编译空桩；日常开发只在自己的独占目录内编写实现，不触碰他人目录和 `.uvprojx`。
2. **契约头文件冻结**：`IF/*.h` 与 `common/can_protocol.h` 为三方契约；确需新增参数或函数时，必须三人同步确认后再统一修改。
3. **Git 分支流程**：三人分别在 `feat/member-a`、`feat/member-b`、`feat/member-c` 分支开发；每次合入 `main` 前须保证 Keil 零报错且主机 `ctest` 全绿。

---

## 2. 4 周总体排期与开发板错峰持有表

| 周次 | 核心里程碑 | F103 板 + 步进蠕动泵 | 野火 F407 主板 | 无板成员的并行工作 |
|---|---|---|---|---|
| **第 1 周**（12/7–12/13） | 各自骨架跑通 + 纯 C 扩展单测通过 | **成员 A** 持有并点亮步进电机 | **成员 B** 持有并跑通骨架与 DWT/温度 | **成员 C** 纯 PC 扩展状态机与 85+ 项 Unity 测试 |
| **第 2 周**（12/14–12/20） | 周五 B 交付全传感器驱动；**周末 C 合流达成三缸保底线** | **成员 A** 完成梯形加减速、量筒标定与 CAN 从站 | 周一–五 **成员 B** 持有；**周末移交成员 C** 集成保底线 | **成员 A** 写好 F407 端 PID/CAN 代码；**成员 C** 写完 RTOS 任务与 CLI |
| **第 3 周**（12/21–12/27） | 流量 PID 闭环 + CAN 双机互通 + LCD/EEPROM 合入 | **成员 A** 接入 CAN 总线双机联调 | **成员 A** 持有调 PID 与 CAN；周末合入 **成员 C** 的 LCD/EEPROM | **成员 B** 搭三缸水路与硬件防干烧接线；**成员 C** 写 NT35510 与 AT24C02 |
| **第 4 周**（12/28–1/3） | 全项故障注入 + 演示视频录制 + 报告与答辩 PPT | 全组共用整机台架联调 | 全组共用整机台架联调 | 三人分章撰写设计报告与答辩准备 |

---

## 3. 成员 A 详细实施步骤（电机闭环与 CAN 子系统）

### Step A1：F407 CAN 回环自测（第 1 周前半，未收货前即可写好或上板验证）
- 查看野火原理图确认板载 TJA1042 对应的 CAN 引脚。
- 在 `MOTOR_CAN/can_master.c` 中配置 `bxCAN` 250 kbit/s（APB1 = 42 MHz，`Prescaler = 12`、`SJW = 1tq`、`BS1 = 11tq`、`BS2 = 2tq`），先用 `CAN_Mode_LoopBack` 模式验证标准帧过滤器与发送/接收中断。
- **验收**：单板回环发送命令帧，能在 RX FIFO0 中断收到完全一致的 8 字节数据。

### Step A2：搭建 `firmware/module_f103/` 工程并点亮步进蠕动泵（第 1 周后半）
- 建立 `STM32F103C8T6` 标准库裸机/定时器工程（注意 `PA11/PA12` 留给 CAN，禁用 USB）。
- 连接 TMC2209（或 A4988）`EN`、`DIR`、`STEP` 引脚（VM 端并联 100 µF 电容）。
- **验收**：上电 `EN` 默认失能不发热，串口/按键触发后蠕动泵平稳转动。

### Step A3：实现步进梯形加减速与量筒体积标定（第 2 周前半）
- 用 F103 `TIM2` 更新中断输出脉冲，在 ISR 中动态调整 `ARR` 实现“低频起步（200 Hz）→ 匀加速 → 匀速（1200 Hz）→ 匀减速停机”梯形曲线。
- 对外封装：`stepper_dose_start_ml(uint16_t tenth_ml)`、`stepper_stop_emergency()`、`stepper_is_busy(uint8_t *pct)`。
- **标定验收**：固定发送 10000 步测量出水体积，换算 `STEPS_PER_ML`；下发 10.0 mL 指令，用量筒实测 3 次误差均 < ±3%。

### Step A4：实现 F103 CAN 从站与断线自治停泵（第 2 周后半）
- 外接 SN65HVD230（3.3 V 供电，确认总线两端 120 Ω 终端与共地）。
- 实现 [can_protocol.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/common/can_protocol.h) 从站逻辑：每 100 ms 发 `0x701` 心跳、每 200 ms 发 `0x301` 进度状态；收到 `0x201` 回 `0x281` 并启动投加；收到 `0x080` 或超过 500 ms 未收到 `0x100` 主控心跳时立即调用 `stepper_stop_emergency()`。
- **验收**：逻辑分析仪抓到 250 kbit/s 标准帧；停止发主控心跳后 500 ms 内步进电机立刻停转。

### Step A5：接手 F407 实现循环泵流量 PID 与正弦造浪（第 3 周前半）
- `MOTOR_CAN/bsp_flow.c`：`TIM4_CH2`（`PB7` FT 引脚）上升沿输入捕获测 YF-S401 周期计算瞬时流量（超过 500 ms 无脉冲归零）+ 一阶低通滤波。
- `MOTOR_CAN/pump_pid.c`：`TIM3_CH1`（`PC6`）输出 20 kHz PWM 驱动 D4184 MOS 模块；50 ms `vTaskDelayUntil` 周期执行带抗积分饱和与限幅的增量式 PID，支持 `OFF / CONST / WAVE` 三模式。
- 干转检测：PWM > 600‰ 且流量连续 3 s < `0.1 L/min` 时自动停泵并调用 `sys_post_async_event(ASYNC_EVENT_PUMP_DRY_RUN)`。
- **验收**：VOFA+ 导出阶跃响应（稳态误差 < 5%、超调 < 15%）与正弦跟踪曲线截图。

### Step A6：CAN 双机联调与故障保护验证（第 3 周后半）
- 将 F407（板载 TJA1042）切回 `CAN_Mode_Normal`，与 F103 共地对接，跑通投加命令、ACK、进度上报与 `ASYNC_EVENT_DOSE_COMPLETED` / `CAN_MODULE_OFFLINE` 上报。
- **验收**：连续下发投加正常完成；投加中途拔掉 CAN 线，F103 停泵、F407 在 500 ms 内报离线。

### Step A7：整机联调与报告撰写（第 4 周）
- 配合实水验证造浪防冲散联动（喂食时暂停循环泵）；撰写报告“循环泵流量 PID 整定、步进梯形加减速标定与 CAN 2.0 分布式通信”章节。

---

## 4. 成员 B 详细实施步骤（传感器、开关执行器与水路台架）

### Step B1：验证 F407 骨架、核对引脚并实现 DWT 微秒延时（第 1 周前半）
- 插回开发板 `J80/J81` 串口跳帽，用 Keil Assistant 编译下载当前 [FishTank.uvprojx](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/MDK/FishTank.uvprojx)，确认绿灯 500 ms 闪烁、串口 115200 正常输出。
- 核对野火原理图确认空闲 GPIO（避开 `PA0`、`PA1/PA7`、`PB3–PB5/PG6`、`PB8/PB9`、`PF6–PF8`、`PG7` 及 NT35510 引脚）。
- 实现 `SENSORS_ACT/bsp_dwt.c`（使能 `CoreDebug->DEMCR` 与 `DWT->CYCCNT` 实现精准 `bsp_delay_us`）。

### Step B2：实现开关执行器与安全 IO 驱动（第 1 周后半）
- `SENSORS_ACT/bsp_actuators.c`：配置进水泵 MOS、排水泵 MOS、12 V 加热片继电器的 GPIO 推挽输出，初始化即置关闭电平，实现 `actuator_set_pump()` 与 `actuator_set_heater()`。
- `SENSORS_ACT/bsp_safety_io.c`：实现浮球开关（连续两次采样消抖）与漏水探针输入（外接 1 MΩ 上拉电阻）。
- **验收**：上电瞬间万用表/LED 确认 3 路执行器无误动作；探针沾水可稳定识别 `sensor_is_leaking() == true`。

### Step B3：实现 DS18B20 非阻塞温度驱动（第 2 周前 2 天）
- `SENSORS_ACT/bsp_ds18b20.c`（数据脚外接 4.7 kΩ 上拉）：移植 1-Wire 读写与 `0x8C` CRC8 校验；读写 bit 时隙前后加临界区保护防止 FreeRTOS 切换打断时序；过滤上电默认值 `85.0 °C`；拆分为 `sensor_temp_request()` 和 `sensor_temp_read_c()`。
- **验收**：连续读 1000 次 CRC 成功率 100%；拔掉探头立即返回非 `APP_OK` 错误码。

### Step B4：实现 HC-SR04 输入捕获液位驱动（第 2 周第 3–4 天）
- `SENSORS_ACT/bsp_hcsr04.c`：先用 `bsp_delay_us` 忙等版验证测距公式，再改用 `TIM4_CH1`（`PB6` 5 V 容忍引脚）双边沿输入捕获 + 30 ms 超时保护 + 5 点中值滤波。
- **验收**：5–40 cm 范围内与刻度尺比对误差 ≤ ±1 cm；遮挡或拔掉 Echo 线 30 ms 内超时返回错误，不死机。

### Step B5：实现 TDS 温度补偿采集并移交 F407（第 2 周第 5 天）
- `SENSORS_ACT/bsp_tds.c`：`ADC1`（`PA5`）+ `DMA2` 连续采样 16 点求平均，结合当前水温按 $V_{25} = V / [1 + 0.02 \times (T - 25)]$ 换算 ppm。
- **验收**：纯净水 / 自来水 / 淡盐水三档数值稳定区分；提交分支并将 F407 硬件移交后续集成。

### Step B6：搭建三缸水路台架与硬件防干烧联锁（第 3 周）
- 准备主缸、补水缸、废水缸 3 个容器及硅胶管路；固定超声波探头（距最高水面 > 2 cm 盲区）、DS18B20、TDS、流量计与漏水探针。
- **安全接线**：严格划分干区（开发板/电源）与湿区（水泵/探头）；所有直流泵两端并联续流二极管；将**浮球开关物理串联进加热片继电器控制回路**作硬件二级防干烧保护；确认 12 V 外部电源与开发板 USB 共地。

### Step B7：整机实水联调与报告撰写（第 4 周）
- 配合实水标定最终液位阈值与温控滞回；撰写报告“硬件架构、传感器滤波校准与硬件安全联锁设计”章节。

---

## 5. 成员 C 详细实施步骤（RTOS 架构、纯 C 状态机单测与交互）

### Step C1：复核主机测试环境与设计扩展状态机（第 1 周前半，纯 PC）
- 按 [README.md](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/README.md) 跑通现有 64 项主机测试。
- 绘制扩展状态机转移表：新增 `WATER_CHANGE`（TDS 超阈值自动“先排后补”）、`FEEDING`（停循环泵 → CAN 定量投加 → 恢复）、`MAINTENANCE`（维护暂停所有自动输出）状态。

### Step C2：纯 C 扩展状态机与 85+ 项主机单元测试（第 1 周后半，纯 PC）
- 扩展 `firmware/app/core/sensor_events.h` 与 `state_machine.c/.h`（保持 100% 纯 C，零 `stm32` / `FreeRTOS` 依赖），加入漏水锁存、浮球低水位、循环泵干转及扩展节点离线处理。
- 在 `tests/host/test_state_machine.c` 补充新状态与新故障测试用例，确保 `ctest` **≥ 85 项用例 0 失败**。

### Step C3：编写 FreeRTOS 任务编排与串口 CLI（第 2 周前半，纯 PC 编写）
- `SYS_UI/sensor_tasks.c`：使用 `vTaskDelayUntil` 周期调用 [sensors_act_if.h](file:///c:/Users/curry/Desktop/AntigravityCode/智能鱼缸/firmware/main_f407/IF/sensors_act_if.h)，投递 `xSensorQueue` 并统计丢包数。
- `SYS_UI/control_task.c`：同时消费传感器队列、命令队列及 `sys_post_async_event()` 异步事件，集成 `manual_watchdog`（手动模式 15 s 无命令自动退出），通过 `status_mutex` 发布全局状态快照；接入 `motor_can_if.h` 完成 `FEEDING` 联动。
- `SYS_UI/diag_task.c`：配置 `IWDG` 独立看门狗，利用 `EventGroup` 收集各核心任务心跳 bit 后再喂狗，定时打印任务栈高水位。
- `SYS_UI/cli_task.c`：解析 `USART1` 命令行（`status`、`mode auto/manual/maint`、`pump fill/drain on/off`、`feed <ml>`、`wave <lpm>`、`ack`、`set tds <ppm>`）。

### Step C4：第 2 周末合流成员 B 达成保底里程碑（第 2 周末，上 F407 板）
- 拉取成员 B 的分支在 F407 上合并编译，跑通 FreeRTOS 多任务 + 状态机 + 串口 CLI + 全传感器 + 3 路开关执行器（**达成可交付保底线**），随后移交 F407 给成员 A。

### Step C5：移植 NT35510 液晶屏 UI 与 AT24C02 参数存储（第 3 周，PC 编写）
- `SYS_UI/ui_lcd_task.c`：基于野火 `bsp_nt35510_lcd` 每 300 ms 读取状态快照，借鉴 `OpenAQUA` `drawLine()` 思路做**行缓存脏比对局部刷新**，显示水温、液位、TDS、流速、系统状态与告警码。
- `SYS_UI/param_store.c`：使用板载 `AT24C02` 保存目标温度、TDS 换水阈值、造浪流速等参数，带 CRC16 校验与损坏回退默认值逻辑。

### Step C6：全系统软件合流（第 3 周末，上 F407 板）
- 与成员 A 分支合并，验证 LCD 实时流速/CAN 在线状态显示、CLI 触发 `feed` 联动暂停循环泵与恢复。

### Step C7：故障注入总验收、录屏与统稿报告（第 4 周）
- 逐项执行 8 项故障注入并记录表：① 拔 DS18B20、② 遮挡超声波、③ 漏水探针滴水、④ 堵住循环泵出水口测干转、⑤ 运行中拔 CAN 线、⑥ 浮球强拉低测硬件/软件双断加热、⑦ 人工注入死循环测 IWDG 复位、⑧ 断电重启验证 AT24C02 参数恢复。
- **第一时间录制完整一镜到底演示视频**（防答辩搬运松线），撰写报告“RTOS 调度架构、状态机、主机单元测试与故障注入验收”章节并统稿 PPT。
