#ifndef BSP_FLOW_H
#define BSP_FLOW_H

#include <stdint.h>

/*
 * [成员 A 负责] YF-S401 霍尔水流量计输入捕获驱动（TIM4_CH2 / PB7）。
 */

/* 流量计诊断快照：用于串口排查 PB7 电平、短间隔毛刺比例与有效脉冲周期 */
typedef struct {
    uint32_t raw_edges;      /* PB7 捕获到的总原始上升沿数 */
    uint32_t short_edges;    /* 被 <4500us 门限拦下的短间隔边沿数 */
    uint32_t valid_pulses;   /* 通过校验的有效水流脉冲数 */
    uint32_t last_raw_us;    /* 最近一次原始边沿间隔 (us) */
    uint32_t last_acc_us;    /* 最近一次有效脉冲周期 (us) */
    uint8_t  pin_level;      /* 当前 PB7 实时电平 (0/1) */
    uint8_t  in_chatter;     /* 当前是否处于持续高频干扰状态 (0/1) */
} bsp_flow_diag_t;

/* 初始化 PB7 与 TIM4_CH2 输入捕获（与成员 B 共享 TIM4 1 MHz 时基，不覆盖 CH1） */
void     bsp_flow_init(void);

/* 获取一阶低通滤波后的实时流速（单位：L/min，范围 0.00 ~ 2.00，超 500 ms 无脉冲自动归零） */
float    bsp_flow_get_filtered_lpm(void);

/* 获取未滤波的原始瞬时流速（单位：L/min，用于 M2 调试与 M3 波形对比） */
float    bsp_flow_get_raw_lpm(void);

/* 获取累计捕获到的有效上升沿脉冲总数（单位：个） */
uint32_t bsp_flow_get_pulse_count(void);

/* 获取 TIM4 16 位计数器溢出总次数（每 +1 对应 65.536 ms，约每秒 +15 次） */
uint32_t bsp_flow_get_ovf_count(void);

/* 获取流量计底层诊断快照（原子读取边沿统计、周期与当前 PB7 引脚电平） */
void     bsp_flow_get_diag(bsp_flow_diag_t *out);

/* TIM4 流量通道中断处理子函数（仅处理 CC2 与 Update，便于与成员 B 共用 TIM4_IRQHandler） */
void     bsp_flow_irq_handler(void);

#endif /* BSP_FLOW_H */


