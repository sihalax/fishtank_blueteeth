#include "stm32f4xx_it.h"

#include "bsp_flow.h"
#include "bsp_hcsr04.h"

/*
 * 异常与共用外设中断分发实现。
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

/*
 * TIM4 全局共享中断入口（1 MHz 时基，PB6=B组HC-SR04 CH1，PB7=A组流量计 CH2+Update）。
 */
void TIM4_IRQHandler(void)
{
    bsp_flow_irq_handler();
    bsp_hcsr04_irq_handler();
}
