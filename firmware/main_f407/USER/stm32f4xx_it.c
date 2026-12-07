#include "stm32f4xx_it.h"

/*
 * 最小异常处理实现。
 * 注意：SVC_Handler、PendSV_Handler 和 SysTick_Handler 已由 FreeRTOSConfig.h
 * 映射到 FreeRTOS 内核端口，此处禁止重复定义。
 */

void NMI_Handler(void)
{
}

void HardFault_Handler(void)
{
    while (1) {
    }
}

void MemManage_Handler(void)
{
    while (1) {
    }
}

void BusFault_Handler(void)
{
    while (1) {
    }
}

void UsageFault_Handler(void)
{
    while (1) {
    }
}

void DebugMon_Handler(void)
{
}
