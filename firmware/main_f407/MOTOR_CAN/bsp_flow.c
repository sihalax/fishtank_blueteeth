#include "bsp_flow.h"

#include "stm32f4xx.h"

/*
 * [成员 A 负责] YF-S401 霍尔水流量计输入捕获驱动（TIM4_CH2 / PB7）。
 *
 * 与成员 B（SENSORS_ACT/bsp_hcsr04.c，TIM4_CH1 / PB6）共用 TIM4 约定：
 *   1. 统一 1 MHz 时基（APB1 定时器时钟 84 MHz，PSC = 83，ARR = 0xFFFF，1 tick = 1 us）；
 *   2. 严禁调用 TIM_DeInit(TIM4)，仅在 TIM4 未使能时初始化时基；
 *   3. 本文件仅配置与清除 CH2（PB7）和 Update 溢出标志，绝不触碰 CH1。
 */

/* YF-S401 标称流量系数 K：f(Hz) = 98 * Q(L/min)，后续实水标定可微调此宏 */
#define FLOW_K_HZ_PER_LPM       98U


/* TIM4 中断抢占优先级：与成员 B 一致，且 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5) */
#define FLOW_TIM4_NVIC_PRIO     6U

/* 脉冲周期合法窗口（单位：us）
 *   - 下限 1000 us（1000 Hz ≈ 10.2 L/min）：滤除霍尔干扰与杜邦线机械弹跳毛刺
 *   - 上限 500000 us（500 ms）：超过 500 ms 无脉冲判定为停流并自动归零
 */
#define FLOW_MIN_PERIOD_US      1000U
#define FLOW_TIMEOUT_US         500000U

/* 16 位 TIM4 每次溢出 65536 us，连续 8 次（524 ms）无脉冲在中断中兜底归零 */
#define FLOW_IDLE_OVF_LIMIT     8U

/* 输出流量物理限幅（单位：mL/min，6000 mL/min = 6.00 L/min，对应 YF-S401 额定上限） */
#define FLOW_MAX_MLPM           6000U

/* TIM4 中断向量归属开关：当前成员 B 的 HC-SR04 未开启，由本文件承接 TIM4_IRQHandler；
 * 后续合流启用 HC-SR04 时，可在共用 TIM4_IRQHandler 中依次调用两个模块的 irq_handler */
#ifndef BSP_A_TIM4_OWNS_IRQ
#define BSP_A_TIM4_OWNS_IRQ     1
#endif

/* TIM4 16 位计数溢出总次数（每 +1 代表 65536 us） */
static volatile uint32_t s_tim4_ovf_cnt  = 0U;

/* 最近一次有效上升沿的 32 位微秒时间戳（高 16 位为溢出次数，低 16 位为 CCR2） */
static volatile uint32_t s_last_edge_us  = 0U;

/* 捕获状态：s_has_prev_edge 表示已记下基准边沿，s_flow_active 表示已有有效流速 */
static volatile uint8_t  s_has_prev_edge = 0U;
static volatile uint8_t  s_flow_active   = 0U;

/* 连续无脉冲的溢出计数（每 65.536 ms 溢出 +1，收到有效边沿清零） */
static volatile uint8_t  s_idle_ovf_cnt  = 0U;

/* 瞬时与滤波流速（单位：mL/min，纯整数计算避免在 ISR 中触发 FPU 压栈） */
static volatile uint32_t s_raw_mlpm      = 0U;
static volatile uint32_t s_filt_mlpm     = 0U;

/* 累计捕获到的有效上升沿脉冲总数（单位：个） */
static volatile uint32_t s_pulse_count   = 0U;

/* 驱动初始化完成标志（防初始化前误读未开时钟的 TIM4 寄存器） */
static uint8_t s_flow_ready = 0U;

/*
 * 在关中断状态下读取当前 32 位微秒时间戳（保证 CNT 与溢出计数原子一致）。
 * 返回值：32 位微秒计数（每 ~71.58 分钟自然回绕）。
 */
static uint32_t flow_get_now_us_locked(void)
{
    uint16_t cnt = (uint16_t)TIM_GetCounter(TIM4);
    uint32_t ovf = s_tim4_ovf_cnt;

    /* 若关中断瞬间 CNT 已从 0xFFFF 回绕到 0，UIF 已置位但 ISR 尚未累加，手动补 +1 */
    if ((TIM_GetFlagStatus(TIM4, TIM_FLAG_Update) != RESET) && (cnt < 0x8000U)) {
        ovf++;
    }
    return (ovf << 16) | (uint32_t)cnt;
}

/*
 * 在关中断保护下检查是否超过 500 ms 无新脉冲，超时则立刻将流速归零。
 */
static void flow_check_timeout_locked(void)
{
    if (s_has_prev_edge != 0U) {
        uint32_t now_us = flow_get_now_us_locked();
        if ((uint32_t)(now_us - s_last_edge_us) >= FLOW_TIMEOUT_US) {
            s_has_prev_edge = 0U;
            s_flow_active   = 0U;
            s_raw_mlpm      = 0U;
            s_filt_mlpm     = 0U;
        }
    }
}

/*
 * 初始化 YF-S401 流量计输入捕获（PB7 / TIM4_CH2，1 MHz 共享时基）。
 * 参数：无。
 * 返回值：无。
 */
void bsp_flow_init(void)
{
    GPIO_InitTypeDef        gpio_init;
    TIM_TimeBaseInitTypeDef tim_base;
    TIM_ICInitTypeDef       tim_ic;
    NVIC_InitTypeDef        nvic_init;

    /* 1. 开启 GPIOB 与 TIM4 时钟（严禁 TIM_DeInit，避免破坏成员 B 的 CH1 配置） */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM4, ENABLE);

    /* 2. 配置 PB7 为 TIM4_CH2 复用输入，启用内部上拉（拔线不悬空且便于杜邦线触地干测） */
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource7, GPIO_AF_TIM4);

    GPIO_StructInit(&gpio_init);
    gpio_init.GPIO_Pin   = GPIO_Pin_7;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_OType = GPIO_OType_PP;
    gpio_init.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOB, &gpio_init);

    /* 4. 仅在 TIM4 尚未运行时初始化共享 1 MHz 时基（若已运行则直接复用成员 B 时基） */
    if ((TIM4->CR1 & TIM_CR1_CEN) == 0U) {
        tim_base.TIM_Prescaler     = 0x83U;
        tim_base.TIM_CounterMode   = TIM_CounterMode_Up;
        tim_base.TIM_Period        = 0xFFFFU;
        tim_base.TIM_ClockDivision = TIM_CKD_DIV1;
        TIM_TimeBaseInit(TIM4, &tim_base);

        /* TIM_TimeBaseInit 内部会触发软件更新事件使 UIF 置 1，必须清标志再开中断 */
        TIM_ClearFlag(TIM4, TIM_FLAG_Update);
    }

    /* 5. 仅配置 TIM4_CH2 上升沿直接捕获与数字滤波（绝不触碰 CH1） */
    TIM_ICStructInit(&tim_ic);
    tim_ic.TIM_Channel     = TIM_Channel_2;
    tim_ic.TIM_ICPolarity  = TIM_ICPolarity_Rising;
    tim_ic.TIM_ICSelection = TIM_ICSelection_DirectTI;
    tim_ic.TIM_ICPrescaler = TIM_ICPSC_DIV1;
    tim_ic.TIM_ICFilter    = 0x0FU;
    TIM_ICInit(TIM4, &tim_ic);

    /* 6. 复位软件捕获状态 */
    s_tim4_ovf_cnt  = 0U;
    s_last_edge_us  = 0U;
    s_has_prev_edge = 0U;
    s_flow_active   = 0U;
    s_idle_ovf_cnt  = 0U;
    s_raw_mlpm      = 0U;
    s_filt_mlpm     = 0U;
    s_pulse_count   = 0U;

    TIM_ClearITPendingBit(TIM4, TIM_IT_CC2);
    TIM_ITConfig(TIM4, TIM_IT_CC2, ENABLE);

    nvic_init.NVIC_IRQChannel = TIM4_IRQn;
    nvic_init.NVIC_IRQChannelPreemptionPriority = FLOW_TIM4_NVIC_PRIO;
    nvic_init.NVIC_IRQChannelSubPriority        = 0U;
    nvic_init.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic_init);

    /* 9. 启动 TIM4 计数器 */
    TIM_Cmd(TIM4, ENABLE);
    s_flow_ready = 1U;
}

/*
 * TIM4 流量通道中断处理子函数（仅处理 CC2 与 Update，不碰成员 B 的 CC1）。
 * 参数：无。
 * 返回值：无。
 */
void bsp_flow_irq_handler(void)
{
    /* 1. 先处理 CH2 捕获：此时 UIF 尚未清除，可准确分辨边沿与溢出的先后顺序 */
    if (TIM_GetITStatus(TIM4, TIM_IT_CC2) != RESET) 
    {
        uint16_t ccr2 = (uint16_t)TIM_GetCapture2(TIM4);
        uint32_t ovf  = s_tim4_ovf_cnt;
        uint32_t now_us;

        /* 竞态修正：若 UIF 已置位且 CCR2 < 0x8000，说明边沿落在计数回绕之后，溢出数需 +1 */
        if ((TIM_GetFlagStatus(TIM4, TIM_FLAG_Update) != RESET) && (ccr2 < 0x8000U)) {
            ovf++;
        }

        TIM_ClearITPendingBit(TIM4, TIM_IT_CC2);

        now_us = (ovf << 16) | (uint32_t)ccr2;

        if (s_has_prev_edge == 0U) 
        {
            /* 停流后第 1 个上升沿：仅建时间基准，等第 2 个上升沿到达后再算周期 */
            s_last_edge_us  = now_us;  // 记下起点时间
            s_has_prev_edge = 1U;      // 标记“已有起点，下个沿就可以算差值了
            s_idle_ovf_cnt  = 0U;      // 收到脉冲，清零空闲溢出计数
            s_pulse_count++;           // 总脉冲数 +1
        } 
        else
        {
            uint32_t delta_us = (uint32_t)(now_us - s_last_edge_us);

            if (delta_us < FLOW_MIN_PERIOD_US) 
            {
                /* 间隔 < 1000 us：判定为毛刺或机械弹跳，直接丢弃且保留原基准时间戳 */
            } 
            else if (delta_us > FLOW_TIMEOUT_US) 
            {
                /* 间隔 > 500 ms：上一边沿已过期，将当前边沿重新作为新起点 */
                s_last_edge_us = now_us;
                s_idle_ovf_cnt = 0U;
                s_pulse_count++;
            } 
            else 
            {
                /* 合法周期：Q(mL/min) = 1,000,000,000 / (K * delta_us)，四舍五入 */
                uint32_t denom    = FLOW_K_HZ_PER_LPM * delta_us;
                uint32_t raw_mlpm = (1000000000UL + (denom / 2U)) / denom;

                if (raw_mlpm > FLOW_MAX_MLPM) {
                    raw_mlpm = FLOW_MAX_MLPM;
                }

                s_last_edge_us = now_us;
                s_idle_ovf_cnt = 0U;
                s_raw_mlpm     = raw_mlpm;
                s_pulse_count++;

                /* 一阶低通滤波：y[k] = 0.25 * x[k] + 0.75 * y[k-1]（纯整数移位，四舍五入） */
                if (s_flow_active == 0U) 
                {
                    s_filt_mlpm   = raw_mlpm;
                    s_flow_active = 1U;
                } 
                else 
                {
                    s_filt_mlpm = (raw_mlpm + (3U * s_filt_mlpm) + 2U) >> 2U;
                }
            }
        }
    }

    /* 2. 再处理 TIM4 溢出中断（每 65536 us 触发一次） */
    if (TIM_GetITStatus(TIM4, TIM_IT_Update) != RESET) {
        TIM_ClearITPendingBit(TIM4, TIM_IT_Update);
        s_tim4_ovf_cnt++;

        /* 连续 8 次溢出（524 ms）无合法脉冲则主动归零，彻底杜绝 71 分钟回绕误判 */
        if (s_idle_ovf_cnt < FLOW_IDLE_OVF_LIMIT) {
            s_idle_ovf_cnt++;
            if (s_idle_ovf_cnt >= FLOW_IDLE_OVF_LIMIT) {
                s_has_prev_edge = 0U;
                s_flow_active   = 0U;
                s_raw_mlpm      = 0U;
                s_filt_mlpm     = 0U;
            }
        }
    }
}

/*
 * 获取一阶低通滤波后的实时流速（单位：L/min，范围 0.00 ~ 6.00）。
 * 参数：无。
 * 返回值：滤波流速（L/min），超时或未初始化返回 0.0f。
 */
float bsp_flow_get_filtered_lpm(void)
{
    uint32_t primask;
    uint32_t filt_mlpm;

    if (s_flow_ready == 0U) {
        return 0.0f;
    }

    /* 关中断原子快照：避免检查超时或读取流速时被 TIM4 ISR 打断 */
    primask = __get_PRIMASK();
    __disable_irq();
    flow_check_timeout_locked();
    filt_mlpm = s_filt_mlpm;
    __set_PRIMASK(primask);

    return (float)filt_mlpm * 0.001f;
}

/*
 * 获取未滤波的原始瞬时流速（单位：L/min，范围 0.00 ~ 6.00）。
 * 参数：无。
 * 返回值：原始流速（L/min），超时或未初始化返回 0.0f。
 */
float bsp_flow_get_raw_lpm(void)
{
    uint32_t primask;
    uint32_t raw_mlpm;

    if (s_flow_ready == 0U) {
        return 0.0f;
    }

    primask = __get_PRIMASK();
    __disable_irq();
    flow_check_timeout_locked();
    raw_mlpm = s_raw_mlpm;
    __set_PRIMASK(primask);

    return (float)raw_mlpm * 0.001f;
}

/*
 * 获取累计捕获到的有效上升沿脉冲总数（单位：个）。
 */
uint32_t bsp_flow_get_pulse_count(void)
{
    return s_pulse_count;
}

/*
 * 获取 TIM4 16 位计数溢出总次数（每 +1 代表 65.536 ms）。
 */
uint32_t bsp_flow_get_ovf_count(void)
{
    return s_tim4_ovf_cnt;
}

#if BSP_A_TIM4_OWNS_IRQ
/*
 * TIM4 全局中断入口（当前由本模块承接，仅分发流量捕获）。
 */
void TIM4_IRQHandler(void)
{
    bsp_flow_irq_handler();
}
#endif
