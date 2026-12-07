# 智能鱼缸测控系统（STM32F407 + FreeRTOS + CAN）

基于 `IOT_Fish_Tank`（FreeRTOS 事件队列、有限状态机、安全联锁与 Unity 测试思想）和 `OpenAQUA`（CAN 模块化与本地安全自治理念）重构升级的分布式智能水族测控系统。

## 目录结构

- `firmware/app/core/`：平台无关的纯 C 核心逻辑（错误码、日志宏、传感事件、状态机、手动模式看门狗）
- `firmware/main_f407/`：野火 STM32F407ZGT6 主控 Keil MDK5 工程（标准外设库 + FreeRTOS V10.6.2）
- `firmware/module_f103/`：扩展模块占位（阶段 5：STM32F103C8T6 + 步进蠕动泵 CAN 节点）
- `common/`：节点间共用协议定义占位（`can_protocol.h`）
- `tests/host/`：PC 端主机单元测试（CMake + GCC + Unity v2.6.1）
- `docs/`：移植说明（[porting-notes.md](docs/porting-notes.md)）、三人分工与实施手册（[team-division.md](docs/team-division.md)）、协议与测试文档

## PC 端单元测试

```sh
cmake -S tests/host -B build/host -G Ninja -DCMAKE_C_COMPILER=gcc
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

> 注：若使用 TDM-GCC 且当前路径包含中文（`智能鱼缸`），需通过 8.3 短路径（如 `C:\Users\curry\Desktop\ANTIGR~1\BFBF~1`）调用 `cmake -S` / `-B`，否则旧版 TDM-GCC/mingw32-make 无法解析 UTF-8 中文目录名。

## 参考声明

本项目核心状态机架构、测试用例思路及部分硬件经验参考自以下仓库（均遵循原仓库版权声明，源码按规范独立重写并改造）：
- `GustavoPellanda/IOT_Fish_Tank`
- `KrisKraa/OpenAQUA`
