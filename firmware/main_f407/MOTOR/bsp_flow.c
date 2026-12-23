#include "bsp_flow.h"

#include <stddef.h>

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
 *   - 下限 4500 us（222 Hz ≈ 2.27 L/min）：滤除 >222 Hz 持续高频干扰（例如 3~5 L/min 虚高读数），
 *     同时给 385 泵满速（~1.09 L/min ≈ 107 Hz）及边沿回弹留足余量
 *   - 上限 500000 us（500 ms）：超过 500 ms 无有效脉冲判定为停流并自动归零
 */
#define FLOW_MIN_PERIOD_US      4500U
#define FLOW_TIMEOUT_US         500000U

/* 16 位 TIM4 每次溢出 65536 us，连续 8 次（524 ms）无有效脉冲在中断中兜底归零 */
#define FLOW_IDLE_OVF_LIMIT     8U

/* 输出流量物理限幅（单位：mL/min，2000 mL/min = 2.00 L/min，高于 385 泵满速并封死虚高读数） */
#define FLOW_MAX_MLPM           2000U

/* 抗混叠与容错准入条件：
 *   - 仅 1~3 次边沿短回弹不破坏已建立的 s_last_accepted_us 与连击计数，避免单个毛刺锁死流速为 0
 *   - 连续 4 次无安静间隔的 <4500 us 边沿才判定为持续高频干扰（s_in_chatter=1）并立刻清零
 *   - 连续 2 拍（3 个主边沿）且相邻周期变化 <= 4 倍即可起报，适配 385 泵脉动水流与启泵加速
 */
#define FLOW_VALID_STREAK_MIN   2U
#define FLOW_CHATTER_CLEAR_CNT  4U
#define FLOW_PERIOD_JITTER_MUL  4U

/* TIM4 中断向量归属开关：合流整机固件时由 stm32f4xx_it.c 统一分发给 A(CH2) 与 B(CH1) */
#ifndef BSP_A_TIM4_OWNS_IRQ
#define BSP_A_TIM4_OWNS_IRQ     0
#endif

/* TIM4 16 位计数溢出总次数（每 +1 代表 65536 us） */
static volatile uint32_t s_tim4_ovf_cnt  = 0U;

/* 双时间戳防混叠 + 防回弹锁死：
 *   - s_last_raw_us     : 每次原始上升沿必更新，判断边沿前是否经历 >=4.5ms 安静期
 *   - s_last_accepted_us: 仅在通过安静期验证的主边沿更新，1~3 次短回弹不影响真实周期测算
 *   - s_last_valid_us   : 仅在发布合法流速时更新，用于 500ms 超时归零
 */
static volatile uint32_t s_last_raw_us      = 0U;
static volatile uint32_t s_last_accepted_us = 0U;
static volatile uint32_t s_last_valid_us    = 0U;
static volatile uint32_t s_prev_period_us   = 0U;

/* 捕获与干扰状态 */
static volatile uint8_t  s_has_prev_edge    = 0U;
static volatile uint8_t  s_flow_active      = 0U;
static volatile uint8_t  s_valid_streak     = 0U;
static volatile uint8_t  s_chatter_cnt      = 0U;
static volatile uint8_t  s_in_chatter       = 0U;

/* 连续无脉冲的溢出计数（每 65.536 ms 溢出 +1，收到主脉冲边沿清零） */
static volatile uint8_t  s_idle_ovf_cnt     = 0U;

/* 瞬时与滤波流速（单位：mL/min，纯整数计算避免在 ISR 中触发 FPU 压栈） */
static volatile uint32_t s_raw_mlpm         = 0U;
static volatile uint32_t s_filt_mlpm        = 0U;

/* 累计有效脉冲与诊断计数器 */
static volatile uint32_t s_pulse_count      = 0U;
static volatile uint32_t s_raw_edge_cnt     = 0U;
static volatile uint32_t s_short_edge_cnt   = 0U;
static volatile uint32_t s_last_raw_gap_us  = 0U;
static volatile uint32_t s_last_acc_gap_us  = 0U;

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
 * 在关中断保护下检查是否超过 500 ms 无有效脉冲（即使持续高频毛刺也要按 s_last_valid_us 归零）。
 */
static void flow_check_timeout_locked(void)
{
    if ((s_flow_active != 0U) || (s_has_prev_edge != 0U)) {
        uint32_t now_us = flow_get_now_us_locked();

        if ((s_flow_active != 0U) &&
            ((uint32_t)(now_us - s_last_valid_us) >= FLOW_TIMEOUT_US)) {
            s_flow_active  = 0U;
            s_raw_mlpm     = 0U;
            s_filt_mlpm    = 0U;
            s_valid_streak = 0U;
        }

        if ((s_has_prev_edge != 0U) &&
            ((uint32_t)(now_us - s_last_raw_us) >= FLOW_TIMEOUT_US)) {
            s_has_prev_edge  = 0U;
            s_in_chatter     = 0U;
            s_chatter_cnt    = 0U;
            s_prev_period_us = 0U;
            s_valid_streak   = 0U;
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
        tim_base.TIM_Prescaler     = 83U;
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
    s_tim4_ovf_cnt     = 0U;
    s_last_raw_us      = 0U;
    s_last_accepted_us = 0U;
    s_last_valid_us    = 0U;
    s_prev_period_us   = 0U;
    s_has_prev_edge    = 0U;
    s_flow_active      = 0U;
    s_valid_streak     = 0U;
    s_chatter_cnt      = 0U;
    s_in_chatter       = 0U;
    s_idle_ovf_cnt     = 0U;
    s_raw_mlpm         = 0U;
    s_filt_mlpm        = 0U;
    s_pulse_count      = 0U;
    s_raw_edge_cnt     = 0U;
    s_short_edge_cnt   = 0U;
    s_last_raw_gap_us  = 0U;
    s_last_acc_gap_us  = 0U;

    TIM_ClearITPendingBit(TIM4, TIM_IT_Update | TIM_IT_CC2);
    TIM_ITConfig(TIM4, TIM_IT_Update | TIM_IT_CC2, ENABLE);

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
        s_raw_edge_cnt++;

        if (s_has_prev_edge == 0U)
        {
            /* 停流后第 1 个上升沿：同时建立原始/接受时间基准 */
            s_last_raw_us      = now_us;
            s_last_accepted_us = now_us;
            s_has_prev_edge    = 1U;
            s_idle_ovf_cnt     = 0U;
            s_valid_streak     = 0U;
            s_chatter_cnt      = 0U;
            s_in_chatter       = 0U;
            s_prev_period_us   = 0U;
        }
        else
        {
            uint32_t raw_gap = (uint32_t)(now_us - s_last_raw_us);

            /* 每次原始边沿无条件推进 s_last_raw_us，彻底阻止高频噪声混叠 */
            s_last_raw_us     = now_us;
            s_last_raw_gap_us = raw_gap;

            if (raw_gap < FLOW_MIN_PERIOD_US)
            {
                /* 短间隔回弹或高频干扰：不改写 s_last_accepted_us、不清 s_idle_ovf_cnt；
                 * 仅当连续 >=4 次无安静间隔的短边沿时才判定为持续干扰并清零
                 */
                s_short_edge_cnt++;
                if (s_chatter_cnt < FLOW_CHATTER_CLEAR_CNT) {
                    s_chatter_cnt++;
                }
                if (s_chatter_cnt >= FLOW_CHATTER_CLEAR_CNT) {
                    s_in_chatter     = 1U;
                    s_valid_streak   = 0U;
                    s_prev_period_us = 0U;
                    s_flow_active    = 0U;
                    s_raw_mlpm       = 0U;
                    s_filt_mlpm      = 0U;
                }
            }
            else if (s_in_chatter != 0U)
            {
                /* 刚从持续高频干扰中走出：本沿仅作新起算基准，不把刚结束的噪声算成水流 */
                s_in_chatter       = 0U;
                s_chatter_cnt      = 0U;
                s_last_accepted_us = now_us;
                s_valid_streak     = 0U;
                s_prev_period_us   = 0U;
                s_idle_ovf_cnt     = 0U;
            }
            else
            {
                uint32_t acc_gap = (uint32_t)(now_us - s_last_accepted_us);

                s_last_accepted_us = now_us;
                s_chatter_cnt      = 0U;
                s_idle_ovf_cnt     = 0U;

                if (acc_gap > FLOW_TIMEOUT_US)
                {
                    /* 间隔 > 500 ms：上一主边沿已过期，将当前边沿重新作为新起点 */
                    s_valid_streak   = 0U;
                    s_prev_period_us = 0U;
                    if ((s_flow_active != 0U) &&
                        ((uint32_t)(now_us - s_last_valid_us) >= FLOW_TIMEOUT_US)) {
                        s_flow_active = 0U;
                        s_raw_mlpm    = 0U;
                        s_filt_mlpm   = 0U;
                    }
                }
                else if (acc_gap >= FLOW_MIN_PERIOD_US)
                {
                    s_last_acc_gap_us = acc_gap;

                    /* 相邻主周期跳变超过 4 倍判定为随机毛刺，重置连击计数 */
                    if ((s_valid_streak > 0U) &&
                        ((acc_gap > (s_prev_period_us * FLOW_PERIOD_JITTER_MUL)) ||
                         ((acc_gap * FLOW_PERIOD_JITTER_MUL) < s_prev_period_us))) {
                        s_valid_streak   = 1U;
                        s_prev_period_us = acc_gap;
                    } else {
                        s_prev_period_us = acc_gap;
                        if (s_valid_streak < FLOW_VALID_STREAK_MIN) {
                            s_valid_streak++;
                        }
                    }

                    /* 连续通过 FLOW_VALID_STREAK_MIN 拍校验后计算并发布流速 */
                    if (s_valid_streak >= FLOW_VALID_STREAK_MIN) {
                        uint32_t denom    = FLOW_K_HZ_PER_LPM * acc_gap;
                        uint32_t raw_mlpm = (1000000000UL + (denom / 2U)) / denom;

                        if (raw_mlpm > FLOW_MAX_MLPM) {
                            raw_mlpm = FLOW_MAX_MLPM;
                        }

                        s_last_valid_us = now_us;
                        s_raw_mlpm      = raw_mlpm;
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
                s_has_prev_edge  = 0U;
                s_flow_active    = 0U;
                s_raw_mlpm       = 0U;
                s_filt_mlpm      = 0U;
                s_valid_streak   = 0U;
                s_chatter_cnt    = 0U;
                s_in_chatter     = 0U;
                s_prev_period_us = 0U;
            }
        }
    }
}

/*
 * 获取一阶低通滤波后的实时流速（单位：L/min，范围 0.00 ~ 2.00）。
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
 * 获取未滤波的原始瞬时流速（单位：L/min，范围 0.00 ~ 2.00）。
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

/*
 * 获取流量计底层诊断快照（原子读取边沿统计、周期与当前 PB7 引脚电平）。
 */
void bsp_flow_get_diag(bsp_flow_diag_t *out)
{
    uint32_t primask;

    if (out == NULL) {
        return;
    }

    primask = __get_PRIMASK();
    __disable_irq();
    out->raw_edges    = s_raw_edge_cnt;
    out->short_edges  = s_short_edge_cnt;
    out->valid_pulses = s_pulse_count;
    out->last_raw_us  = s_last_raw_gap_us;
    out->last_acc_us  = s_last_acc_gap_us;
    out->in_chatter   = s_in_chatter;
    __set_PRIMASK(primask);

    out->pin_level = (s_flow_ready != 0U)
                     ? (uint8_t)GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_7)
                     : 0U;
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


