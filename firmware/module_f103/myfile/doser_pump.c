#include "doser_pump.h"

#include <stddef.h>
#include "stm32f10x.h"

#include "bsp_tick.h"

/*
 * [成员 A 负责] 卡默尔 12V 直流蠕动泵定量投加实现（TIM2_CH1 / PA0 -> D4184 #4）。
 */

/* TIM2 1 kHz PWM 参数（APB1=36 MHz -> TIM2 时钟 72 MHz，72MHz/(71+1)=1 MHz，1MHz/(999+1)=1 kHz） */
#define DOSER_TIM2_PRESCALER         71U
#define DOSER_TIM2_PERIOD            999U

/* 巡航占空比与软启时间（800‰ 兼顾稳定流速与小剂量重复性；100 ms 软启抑电流冲击） */
#define DOSER_CRUISE_PWM_PERMILLE    800U
#define DOSER_SOFT_START_MS          100U

/* 安全物理上限：单次最大投加 200.0 mL（2000），单次最长允许运行 180 秒 */
#define DOSER_MAX_VOLUME_TENTH_ML    2000U
#define DOSER_MAX_RUN_MS             180000U

/* 内部运行状态变量 */
static can_doser_state_t s_state           = CAN_DOSER_IDLE;
static uint8_t           s_fault_code      = DOSER_ERR_NONE;
static uint8_t           s_progress_pct    = 0U;
static uint16_t          s_target_tenth_ml = 0U;
static uint16_t          s_dosed_tenth_ml  = 0U;
static uint16_t          s_pwm_permille    = 0U;

static uint32_t          s_start_ms        = 0U;
static uint32_t          s_flow_ms         = 0U; /* 纯有效出水时长（ms） */
static uint32_t          s_total_ms        = 0U; /* 总运行时长 = 有效时长 + 死区补偿（ms） */
static uint8_t           s_is_timed_mode   = 0U; /* 1=标定/排空定时模式，0=定量投加模式 */

/*
 * 写入 TIM2_CH1 硬件占空比寄存器并更新缓存（0 ~ 1000‰）。
 */
static void doser_pwm_apply(uint16_t permille)
{
    if (permille > 1000U) {
        permille = 1000U;
    }
    s_pwm_permille = permille;
    TIM_SetCompare1(TIM2, permille);
}

/*
 * 初始化 PA0 (TIM2_CH1) 为 1 kHz PWM，默认 0% 停泵。
 */
void doser_pump_init(void)
{
    GPIO_InitTypeDef        gpio_init;
    TIM_TimeBaseInitTypeDef tim_base;
    TIM_OCInitTypeDef       tim_oc;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

    /* PA0 默认复用为 TIM2_CH1，无需重映射 */
    gpio_init.GPIO_Pin   = GPIO_Pin_0;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpio_init);

    TIM_Cmd(TIM2, DISABLE);

    TIM_TimeBaseStructInit(&tim_base);
    tim_base.TIM_Prescaler     = DOSER_TIM2_PRESCALER;
    tim_base.TIM_CounterMode   = TIM_CounterMode_Up;
    tim_base.TIM_Period        = DOSER_TIM2_PERIOD;
    tim_base.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM2, &tim_base);

    /* PWM1 高电平有效，初值脉冲为 0 保证上电绝对关断 D4184 #4 */
    TIM_OCStructInit(&tim_oc);
    tim_oc.TIM_OCMode      = TIM_OCMode_PWM1;
    tim_oc.TIM_OutputState = TIM_OutputState_Enable;
    tim_oc.TIM_Pulse       = 0U;
    tim_oc.TIM_OCPolarity  = TIM_OCPolarity_High;
    TIM_OC1Init(TIM2, &tim_oc);

    TIM_OC1PreloadConfig(TIM2, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(TIM2, ENABLE);

    doser_pwm_apply(0U);
    TIM_Cmd(TIM2, ENABLE);

    s_state           = CAN_DOSER_IDLE;
    s_fault_code      = DOSER_ERR_NONE;
    s_progress_pct    = 0U;
    s_target_tenth_ml = 0U;
    s_dosed_tenth_ml  = 0U;
}

/*
 * 启动定量投加任务。
 * 参数：volume_tenth_ml - 目标投加量（0.1 mL，范围 1 ~ 2000）。
 * 返回值：DOSER_ERR_NONE(0) 表示成功受理，其余为拒绝错误码。
 */
uint8_t doser_start_tenth_ml(uint16_t volume_tenth_ml)
{
    uint32_t flow_ms;
    uint32_t total_ms;

    if ((volume_tenth_ml == 0U) || (volume_tenth_ml > DOSER_MAX_VOLUME_TENTH_ML)) {
        return DOSER_ERR_INVALID_ARG;
    }
    if (s_state == CAN_DOSER_RUNNING) {
        return DOSER_ERR_BUSY;
    }

    /* T_flow(ms) = volume_tenth_ml * 60000 / DOSER_FLOW_TENTH_ML_PER_MIN（四舍五入） */
    flow_ms = (((uint32_t)volume_tenth_ml * 60000UL) + (DOSER_FLOW_TENTH_ML_PER_MIN / 2U))
              / DOSER_FLOW_TENTH_ML_PER_MIN;
    if (flow_ms == 0U) {
        flow_ms = 1U;
    }
    total_ms = flow_ms + DOSER_DEADTIME_MS;
    if (total_ms > DOSER_MAX_RUN_MS) {
        return DOSER_ERR_INVALID_ARG;
    }

    s_target_tenth_ml = volume_tenth_ml;
    s_dosed_tenth_ml  = 0U;
    s_progress_pct    = 0U;
    s_fault_code      = DOSER_ERR_NONE;
    s_flow_ms         = flow_ms;
    s_total_ms        = total_ms;
    s_is_timed_mode   = 0U;
    s_start_ms        = bsp_millis();
    s_state           = CAN_DOSER_RUNNING;

    return DOSER_ERR_NONE;
}

/*
 * 启动纯定时运行（用于排空灌管与 15 秒量筒标定）。
 * 参数：duration_ms - 持续毫秒数（1 ~ 180000）。
 */
uint8_t doser_start_timed_ms(uint32_t duration_ms)
{
    if ((duration_ms == 0U) || (duration_ms > DOSER_MAX_RUN_MS)) {
        return DOSER_ERR_INVALID_ARG;
    }
    if (s_state == CAN_DOSER_RUNNING) {
        return DOSER_ERR_BUSY;
    }

    s_target_tenth_ml = 0U;
    s_dosed_tenth_ml  = 0U;
    s_progress_pct    = 0U;
    s_fault_code      = DOSER_ERR_NONE;
    s_flow_ms         = duration_ms;
    s_total_ms        = duration_ms;
    s_is_timed_mode   = 1U;
    s_start_ms        = bsp_millis();
    s_state           = CAN_DOSER_RUNNING;

    return DOSER_ERR_NONE;
}

/*
 * 正常停止当前投加并回到空闲态。
 */
void doser_stop_normal(void)
{
    doser_pwm_apply(0U);
    s_state      = CAN_DOSER_IDLE;
    s_fault_code = DOSER_ERR_NONE;
}

/*
 * 紧急停止：立即写硬件 CCR1=0 切断电机供电，并置 FAULT 状态。
 * 参数：fault_code - 触发急停的原因码（如 DOSER_ERR_ESTOP / DOSER_ERR_HEARTBEAT_TIMEOUT）。
 */
void doser_stop_emergency(uint8_t fault_code)
{
    /* 安全铁律：必须第一时间直接写硬件 PWM 归零，不能只改软件状态 */
    doser_pwm_apply(0U);
    s_state      = CAN_DOSER_FAULT;
    s_fault_code = (fault_code != DOSER_ERR_NONE) ? fault_code : DOSER_ERR_ESTOP;
}

/*
 * 非阻塞轮询函数：主循环每拍调用，负责软启斜坡、进度计算与精准到时停泵。
 */
void doser_poll(void)
{
    uint32_t elapsed_ms;
    uint32_t eff_ms;
    uint16_t pwm_cmd;

    if (s_state != CAN_DOSER_RUNNING) {
        return;
    }

    elapsed_ms = (uint32_t)(bsp_millis() - s_start_ms);

    /* 硬超时兜底保护：防止任意异常导致蠕动泵无限抽液 */
    if (elapsed_ms >= DOSER_MAX_RUN_MS) {
        doser_stop_emergency(DOSER_ERR_RUN_TIMEOUT);
        return;
    }

    /* 达到目标时长：瞬断停泵（利用蠕动泵滚轮天然夹管防滴漏） */
    if (elapsed_ms >= s_total_ms) {
        doser_pwm_apply(0U);
        s_progress_pct   = 100U;
        s_dosed_tenth_ml = s_target_tenth_ml;
        s_state          = CAN_DOSER_DONE;
        return;
    }

    /* 前 100 ms 线性软启（0 -> 800‰），之后保持 800‰ 恒定巡航 */
    if (elapsed_ms < DOSER_SOFT_START_MS) {
        pwm_cmd = (uint16_t)((elapsed_ms * DOSER_CRUISE_PWM_PERMILLE) / DOSER_SOFT_START_MS);
    } else {
        pwm_cmd = DOSER_CRUISE_PWM_PERMILLE;
    }
    doser_pwm_apply(pwm_cmd);

    /* 实时折算进度百分比与已投加体积（扣除起步死区） */
    if (s_is_timed_mode != 0U) {
        s_progress_pct   = (uint8_t)((elapsed_ms * 100UL) / s_total_ms);
        s_dosed_tenth_ml = 0U;
    } else {
        eff_ms = (elapsed_ms > DOSER_DEADTIME_MS) ? (elapsed_ms - DOSER_DEADTIME_MS) : 0U;
        if (eff_ms > s_flow_ms) {
            eff_ms = s_flow_ms;
        }
        s_progress_pct   = (uint8_t)((eff_ms * 100UL) / s_flow_ms);
        s_dosed_tenth_ml = (uint16_t)((eff_ms * DOSER_FLOW_TENTH_ML_PER_MIN) / 60000UL);
        if (s_dosed_tenth_ml > s_target_tenth_ml) {
            s_dosed_tenth_ml = s_target_tenth_ml;
        }
    }
}

/*
 * 读取当前蠕动泵状态快照。
 */
void doser_get_status(doser_status_t *out)
{
    if (out == NULL) {
        return;
    }
    out->state           = s_state;
    out->progress_pct    = s_progress_pct;
    out->dosed_tenth_ml  = s_dosed_tenth_ml;
    out->target_tenth_ml = s_target_tenth_ml;
    out->pwm_permille    = s_pwm_permille;
    out->fault_code      = s_fault_code;
}