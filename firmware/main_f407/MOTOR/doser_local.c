#include "doser_local.h"

#include <stdio.h>

#include "stm32f4xx.h"
#include "FreeRTOS.h"
#include "task.h"

#include "motor_can_if.h"
#include "pump_pid.h"
#include "sys_event_if.h"

/*
 * [成员 A 负责] 卡默尔 12V 直流蠕动泵 F407 本地直驱实现（PE5 / TIM9_CH1 -> D4184 #4）。
 *
 * 硬件依据（野火 F407 霸天虎 V2 原理图 P4/P5/P8）：
 *   - PE5 (J17 Pin 14 / CN3 Pin 26) 无任何板载芯片复用与外接上拉，上电配置内部下拉。
 *   - TIM9 挂在 APB2（PCLK2 = 84 MHz，APB2 分频为 /2 -> TIM9 内部时钟 168 MHz）：
 *     PSC = 167 -> 1 MHz 计数时钟，ARR = 999 -> 精确 1 kHz PWM（与 D4184 光耦完全匹配）。
 */

#define DOSER_TIM9_PRESCALER       167U
#define DOSER_TIM9_PERIOD          999U
#define DOSER_TASK_STACK_WORDS     256U
#define DOSER_TASK_PRIORITY        3U
#define DOSER_TASK_PERIOD_MS       20U

static volatile can_doser_state_t s_state           = CAN_DOSER_IDLE;
static volatile uint8_t           s_fault_code      = DOSER_ERR_NONE;
static volatile uint8_t           s_progress_pct    = 0U;
static volatile uint16_t          s_target_tenth_ml = 0U;
static volatile uint16_t          s_dosed_tenth_ml  = 0U;
static volatile uint16_t          s_pwm_permille    = 0U;

static uint32_t                   s_start_ms        = 0U;
static uint32_t                   s_flow_ms         = 0U;
static uint32_t                   s_total_ms        = 0U;
static uint8_t                    s_is_timed_mode   = 0U;
static uint8_t                    s_last_logged_pct = 0xFFU;
static uint8_t                    s_task_created    = 0U;

static uint32_t doser_now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static void doser_pwm_apply(uint16_t permille)
{
    if (permille > 1000U) {
        permille = 1000U;
    }
    s_pwm_permille = permille;
    TIM_SetCompare1(TIM9, permille);
}

static void doser_hw_init(void)
{
    GPIO_InitTypeDef        gpio;
    TIM_TimeBaseInitTypeDef tim_base;
    TIM_OCInitTypeDef       tim_oc;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOE, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_TIM9, ENABLE);

    GPIO_PinAFConfig(GPIOE, GPIO_PinSource5, GPIO_AF_TIM9);

    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin   = GPIO_Pin_5;
    gpio.GPIO_Mode  = GPIO_Mode_AF;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_DOWN;
    GPIO_Init(GPIOE, &gpio);

    TIM_Cmd(TIM9, DISABLE);

    TIM_TimeBaseStructInit(&tim_base);
    tim_base.TIM_Prescaler     = DOSER_TIM9_PRESCALER;
    tim_base.TIM_CounterMode   = TIM_CounterMode_Up;
    tim_base.TIM_Period        = DOSER_TIM9_PERIOD;
    tim_base.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM9, &tim_base);

    /* PWM1 高电平有效，初值 0 确保上电/复位期间 D4184 #4 绝对关断 */
    TIM_OCStructInit(&tim_oc);
    tim_oc.TIM_OCMode      = TIM_OCMode_PWM1;
    tim_oc.TIM_OutputState = TIM_OutputState_Enable;
    tim_oc.TIM_Pulse       = 0U;
    tim_oc.TIM_OCPolarity  = TIM_OCPolarity_High;
    TIM_OC1Init(TIM9, &tim_oc);

    TIM_OC1PreloadConfig(TIM9, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(TIM9, ENABLE);

    doser_pwm_apply(0U);
    TIM_Cmd(TIM9, ENABLE);
}

static void doser_local_task(void *pvParameters)
{
    TickType_t last_wake;
    (void)pvParameters;

    last_wake = xTaskGetTickCount();

    for (;;) {
        bool     log_progress = false;
        bool     log_done     = false;
        bool     log_timeout  = false;
        bool     was_timed    = false;
        uint8_t  pct_copy     = 0U;
        uint16_t dosed_copy   = 0U;
        uint32_t elapsed_ms   = 0U;
        uint32_t total_copy   = 0U;

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(DOSER_TASK_PERIOD_MS));

        taskENTER_CRITICAL();
        if (s_state == CAN_DOSER_RUNNING) {
            uint32_t now_ms = doser_now_ms();
            elapsed_ms = (uint32_t)(now_ms - s_start_ms);
            was_timed  = (s_is_timed_mode != 0U);
            total_copy = s_total_ms;

            if (elapsed_ms >= DOSER_MAX_RUN_MS) {
                doser_pwm_apply(0U);
                s_state      = CAN_DOSER_FAULT;
                s_fault_code = DOSER_ERR_RUN_TIMEOUT;
                log_timeout  = true;
            } else if (elapsed_ms >= s_total_ms) {
                doser_pwm_apply(0U);
                s_progress_pct   = 100U;
                s_dosed_tenth_ml = s_target_tenth_ml;
                s_state          = CAN_DOSER_DONE;
                dosed_copy       = s_dosed_tenth_ml;
                log_done         = true;
            } else {
                uint16_t pwm_cmd;
                if (elapsed_ms < DOSER_SOFT_START_MS) {
                    pwm_cmd = (uint16_t)((elapsed_ms * DOSER_CRUISE_PWM_PERMILLE) / DOSER_SOFT_START_MS);
                } else {
                    pwm_cmd = DOSER_CRUISE_PWM_PERMILLE;
                }
                doser_pwm_apply(pwm_cmd);

                if (was_timed) {
                    s_progress_pct   = (uint8_t)((elapsed_ms * 100UL) / s_total_ms);
                    s_dosed_tenth_ml = 0U;
                } else {
                    uint32_t eff_ms = (elapsed_ms > DOSER_DEADTIME_MS)
                                          ? (elapsed_ms - DOSER_DEADTIME_MS)
                                          : 0U;
                    if (eff_ms > s_flow_ms) {
                        eff_ms = s_flow_ms;
                    }
                    s_progress_pct   = (uint8_t)((eff_ms * 100UL) / s_flow_ms);
                    s_dosed_tenth_ml = (uint16_t)((eff_ms * DOSER_FLOW_TENTH_ML_PER_MIN) / 60000UL);
                    if (s_dosed_tenth_ml > s_target_tenth_ml) {
                        s_dosed_tenth_ml = s_target_tenth_ml;
                    }
                }

                if ((s_last_logged_pct == 0xFFU) ||
                    (s_progress_pct >= (uint8_t)(s_last_logged_pct + 10U))) {
                    s_last_logged_pct = s_progress_pct;
                    pct_copy          = s_progress_pct;
                    dosed_copy        = s_dosed_tenth_ml;
                    log_progress      = true;
                }
            }
        }
        taskEXIT_CRITICAL();

        if (log_timeout) {
            printf("[DOSER] 警告: 蠕动泵运行超时故障停机！(故障码=%u)\r\n",
                   (unsigned int)DOSER_ERR_RUN_TIMEOUT);
            if (!was_timed) {
                (void)sys_post_async_event(ASYNC_EVENT_DOSE_FAULT);
            }
        } else if (log_done) {
            if (was_timed) {
                printf("[DOSER] 本地 PE5 定时运行完成 (%lu ms)\r\n",
                       (unsigned long)total_copy);
            } else {
                printf("[DOSER] 本地 PE5 定量投加完成！累计已投=%.1f mL\r\n",
                       (double)dosed_copy * 0.1);
                (void)sys_post_async_event(ASYNC_EVENT_DOSE_COMPLETED);
            }
        } else if (log_progress) {
            if (was_timed) {
                printf("[DOSER] 蠕动泵定时运行: 进度=%u%% (%lu/%lu ms)\r\n",
                       (unsigned int)pct_copy,
                       (unsigned long)elapsed_ms,
                       (unsigned long)total_copy);
            } else {
                printf("[DOSER] 蠕动泵投加中: 进度=%u%% | 已投=%.1f mL\r\n",
                       (unsigned int)pct_copy,
                       (double)dosed_copy * 0.1);
            }
        }
    }
}

void doser_local_init(void)
{
    doser_hw_init();

    taskENTER_CRITICAL();
    s_state           = CAN_DOSER_IDLE;
    s_fault_code      = DOSER_ERR_NONE;
    s_progress_pct    = 0U;
    s_target_tenth_ml = 0U;
    s_dosed_tenth_ml  = 0U;
    s_last_logged_pct = 0xFFU;
    taskEXIT_CRITICAL();

    if (s_task_created == 0U) {
        BaseType_t ret = xTaskCreate(doser_local_task, "doser",
                                     DOSER_TASK_STACK_WORDS, NULL,
                                     DOSER_TASK_PRIORITY, NULL);
        if (ret == pdPASS) {
            s_task_created = 1U;
            printf("[DOSER] 成功: 本地 PE5 (TIM9_CH1, 1 kHz PWM) 蠕动泵就绪\r\n");
        } else {
            printf("[DOSER] 错误: 创建 doser 任务失败\r\n");
        }
    }
}

app_err_t doser_local_start_tenth_ml(uint16_t volume_tenth_ml)
{
    uint32_t flow_ms;
    uint32_t total_ms;

    if ((volume_tenth_ml == 0U) || (volume_tenth_ml > DOSER_MAX_VOLUME_TENTH_ML)) {
        return APP_ERR_INVALID_ARG;
    }

    flow_ms = (((uint32_t)volume_tenth_ml * 60000UL) + (DOSER_FLOW_TENTH_ML_PER_MIN / 2U))
              / DOSER_FLOW_TENTH_ML_PER_MIN;
    if (flow_ms == 0U) {
        flow_ms = 1U;
    }
    total_ms = flow_ms + DOSER_DEADTIME_MS;
    if (total_ms > DOSER_MAX_RUN_MS) {
        return APP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL();
    if (s_state == CAN_DOSER_RUNNING) {
        taskEXIT_CRITICAL();
        return APP_ERR_INVALID_STATE;
    }
    s_target_tenth_ml = volume_tenth_ml;
    s_dosed_tenth_ml  = 0U;
    s_progress_pct    = 0U;
    s_fault_code      = DOSER_ERR_NONE;
    s_flow_ms         = flow_ms;
    s_total_ms        = total_ms;
    s_is_timed_mode   = 0U;
    s_last_logged_pct = 0U;
    s_start_ms        = doser_now_ms();
    s_state           = CAN_DOSER_RUNNING;
    taskEXIT_CRITICAL();

    printf("[DOSER] 投加指令已受理！目标=%.1f mL (预计 %.1f s, PE5 TIM9_CH1)\r\n",
           (double)volume_tenth_ml * 0.1, (double)total_ms * 0.001);
    return APP_OK;
}

app_err_t doser_local_start_timed_ms(uint32_t duration_ms)
{
    if ((duration_ms == 0U) || (duration_ms > DOSER_MAX_RUN_MS)) {
        return APP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL();
    if (s_state == CAN_DOSER_RUNNING) {
        taskEXIT_CRITICAL();
        return APP_ERR_INVALID_STATE;
    }
    s_target_tenth_ml = 0U;
    s_dosed_tenth_ml  = 0U;
    s_progress_pct    = 0U;
    s_fault_code      = DOSER_ERR_NONE;
    s_flow_ms         = duration_ms;
    s_total_ms        = duration_ms;
    s_is_timed_mode   = 1U;
    s_last_logged_pct = 0U;
    s_start_ms        = doser_now_ms();
    s_state           = CAN_DOSER_RUNNING;
    taskEXIT_CRITICAL();

    printf("[DOSER] 启动定时运行: %.1f s (PE5 TIM9_CH1)\r\n",
           (double)duration_ms * 0.001);
    return APP_OK;
}

void doser_local_stop_normal(void)
{
    taskENTER_CRITICAL();
    doser_pwm_apply(0U);
    s_state      = CAN_DOSER_IDLE;
    s_fault_code = DOSER_ERR_NONE;
    taskEXIT_CRITICAL();
}

void doser_local_stop_emergency(uint8_t fault_code)
{
    taskENTER_CRITICAL();
    doser_pwm_apply(0U);
    s_state      = CAN_DOSER_FAULT;
    s_fault_code = (fault_code != DOSER_ERR_NONE) ? fault_code : DOSER_ERR_ESTOP;
    taskEXIT_CRITICAL();
}

bool doser_local_is_running(void)
{
    return (s_state == CAN_DOSER_RUNNING);
}

void doser_local_get_status(doser_local_status_t *out)
{
    if (out == NULL) {
        return;
    }
    taskENTER_CRITICAL();
    out->state           = s_state;
    out->progress_pct    = s_progress_pct;
    out->dosed_tenth_ml  = s_dosed_tenth_ml;
    out->target_tenth_ml = s_target_tenth_ml;
    out->pwm_permille    = s_pwm_permille;
    out->fault_code      = s_fault_code;
    taskEXIT_CRITICAL();
}

/* ==================== 成员 A 对外契约适配（实现 IF/motor_can_if.h） ==================== */

void motor_can_init(void)
{
    pump_pid_init();
    doser_local_init();
}

app_err_t can_master_start_dosing(uint16_t volume_tenth_ml)
{
    return doser_local_start_tenth_ml(volume_tenth_ml);
}

app_err_t can_master_stop_dosing(void)
{
    doser_local_stop_normal();
    return APP_OK;
}

bool can_master_is_module_online(void)
{
    return true;
}

