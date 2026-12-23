#include "pump_pid.h"

#include <math.h>
#include <stdio.h>

#include "stm32f4xx.h"
#include "FreeRTOS.h"
#include "task.h"

#include "bsp_flow.h"
#include "sys_event_if.h"

/*
 * [成员 A 负责] 385 循环泵闭环 PID + 正弦造浪 + 干转保护。
 *
 * 硬件约束：
 *   - PC6 (TIM3_CH1, GPIO_AF_TIM3) -> 隔离 D4184 #3 控制端 PWM/+；
 *   - PWM 频率 1 kHz（PSC=83, ARR=999 -> 1 MHz / 1000 = 1 kHz，适配光耦 D4184 响应速度）；
 *   - TIM3->CCR1 数值 0~1000 直接对应占空比千分比 0~1000‰。
 */

/* TIM3 1 kHz PWM 参数（APB1=42 MHz -> TIM3 时钟 84 MHz，84MHz/(83+1)=1 MHz，1MHz/(999+1)=1 kHz） */
#define PUMP_TIM3_PRESCALER         83U
#define PUMP_TIM3_PERIOD            999U

/* PWM 占空比千分比上下限（单位：‰，0=全关，1000=全开） */
#define PUMP_PWM_MIN_PERMILLE       0U
#define PUMP_PWM_MAX_PERMILLE       1000U

/* PID 控制任务周期与调度配置（优先级 3 低于 app_init_task 的 4，确保队列建完再跑） */
#define PUMP_PID_PERIOD_MS          50U
#define PUMP_PID_TASK_STACK_WORDS   384U
#define PUMP_PID_TASK_PRIORITY      3U

/* 385 泵流速设定物理边界（单位：L/min，实测满速上限 1.0 L/min，波谷须 >= 0.4 防触发 0.3 干转） */
#define PUMP_TARGET_MIN_LPM         0.0f
#define PUMP_TARGET_MAX_LPM         1.0f
#define PUMP_WAVE_MIN_LPM           0.4f
#define PUMP_WAVE_PERIOD_MIN_MS     1000U
#define PUMP_WAVE_PERIOD_MAX_MS     60000U

/* 默认正弦造浪参数：基准 0.7 L/min、幅值 ±0.3 L/min（0.4~1.0 L/min）、周期 8 s */
#define PUMP_DEFAULT_WAVE_BASE_LPM  0.7f
#define PUMP_DEFAULT_WAVE_AMP_LPM   0.3f
#define PUMP_DEFAULT_WAVE_PERIOD_MS 8000U

/* 默认离散增量式 PID 增益与造浪增量前馈系数（基于 50 ms 采样周期，适配 385 泵 0~1.0 L/min 曲线） */
#define PUMP_DEFAULT_KP             380.0f
#define PUMP_DEFAULT_KI             90.0f
#define PUMP_DEFAULT_KD             10.0f
#define PUMP_WAVE_FF_GAIN           450.0f

/* 单拍 PWM 最大变化量（‰ / 50 ms），提供软启停防 12V 电源冲击 */
#define PUMP_PID_MAX_DU_PERMILLE    150.0f

/* 干转保护阈值：PWM > 600‰ 且连续 3000 ms（60 拍 × 50 ms）流速 < 0.3 L/min */
#define PUMP_DRY_RUN_PWM_THRESH     600U
#define PUMP_DRY_RUN_FLOW_THRESH    0.3f
#define PUMP_DRY_RUN_LIMIT_TICKS    (3000U / PUMP_PID_PERIOD_MS)

/* 2*PI 单精度常量（避免非标准 M_PI 宏在 C99 下缺失） */
#define PUMP_TWO_PI_F               6.2831853f

/* 受临界区保护的共享设定参数（控制任务/CLI 写，PID 任务读） */
static volatile circ_pump_mode_t s_mode           = CIRC_PUMP_MODE_OFF;
static volatile float            s_const_lpm      = 0.0f;
static volatile float            s_wave_base_lpm  = PUMP_DEFAULT_WAVE_BASE_LPM;
static volatile float            s_wave_amp_lpm   = PUMP_DEFAULT_WAVE_AMP_LPM;
static volatile uint32_t         s_wave_period_ms = PUMP_DEFAULT_WAVE_PERIOD_MS;
static volatile float            s_kp             = PUMP_DEFAULT_KP;
static volatile float            s_ki             = PUMP_DEFAULT_KI;
static volatile float            s_kd             = PUMP_DEFAULT_KD;

/* 模式切换/重置请求标志：置 1 时由 PID 任务在本拍无扰复位历史量 */
static volatile uint8_t          s_pid_reset_req  = 1U;

/* PID 任务发布给外部观测的实时状态 */
static volatile float            s_active_sp_lpm  = 0.0f;
static volatile uint16_t         s_pwm_permille   = 0U;
static volatile bool             s_dry_run_latch  = false;

/* 防止重复初始化重复创建任务 */
static uint8_t                   s_pid_inited     = 0U;

/*
 * 浮点区间限幅工具函数。
 */
static float pump_clamp_f(float val, float min_v, float max_v)
{
    if (val < min_v) {
        return min_v;
    }
    if (val > max_v) {
        return max_v;
    }
    return val;
}

/*
 * 更新 TIM3_CH1 硬件 PWM 占空比并同步千分比缓存（参数范围：0 ~ 1000‰）。
 */
static void pump_pwm_apply(uint16_t permille)
{
    if (permille > PUMP_PWM_MAX_PERMILLE) {
        permille = PUMP_PWM_MAX_PERMILLE;
    }
    s_pwm_permille = permille;
    TIM_SetCompare1(TIM3, (uint32_t)permille);
}

/*
 * 初始化 PC6 (TIM3_CH1) 为 1 kHz PWM 输出，默认占空比 0% 确保上电绝对停泵。
 */
static void pump_pwm_hw_init(void)
{
    GPIO_InitTypeDef        gpio_init;
    TIM_TimeBaseInitTypeDef tim_base;
    TIM_OCInitTypeDef       tim_oc;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOC, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM3, ENABLE);

    /* 先将 PC6 复用至 TIM3_CH1 并启用内部下拉，防止复位瞬间驱动 D4184 误导通 */
    GPIO_PinAFConfig(GPIOC, GPIO_PinSource6, GPIO_AF_TIM3);

    GPIO_StructInit(&gpio_init);
    gpio_init.GPIO_Pin   = GPIO_Pin_6;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_OType = GPIO_OType_PP;
    gpio_init.GPIO_PuPd  = GPIO_PuPd_DOWN;
    GPIO_Init(GPIOC, &gpio_init);

    TIM_Cmd(TIM3, DISABLE);

    TIM_TimeBaseStructInit(&tim_base);
    tim_base.TIM_Prescaler     = PUMP_TIM3_PRESCALER;
    tim_base.TIM_CounterMode   = TIM_CounterMode_Up;
    tim_base.TIM_Period        = PUMP_TIM3_PERIOD;
    tim_base.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM3, &tim_base);

    /* PWM1 模式高电平有效：CNT < CCR1 时输出高；CCR1=0 全灭，CCR1=1000 全亮 */
    TIM_OCStructInit(&tim_oc);
    tim_oc.TIM_OCMode      = TIM_OCMode_PWM1;
    tim_oc.TIM_OutputState = TIM_OutputState_Enable;
    tim_oc.TIM_Pulse       = 0U;
    tim_oc.TIM_OCPolarity  = TIM_OCPolarity_High;
    TIM_OC1Init(TIM3, &tim_oc);

    /* 开启预装载：CCR1 变更在下一 PWM 周期边沿生效，避免半周期毛刺 */
    TIM_OC1PreloadConfig(TIM3, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(TIM3, ENABLE);

    pump_pwm_apply(0U);
    TIM_Cmd(TIM3, ENABLE);
}

/*
 * 385 循环泵 50 ms 固定周期闭环控制任务：
 * 依次完成参数快照 -> 流速采集 -> 模式/造浪目标生成 -> 微分先行增量式 PID -> 干转保护。
 */
static void pump_pid_task(void *pvParameters)
{
    TickType_t last_wake;
    float            u_pwm_f         = 0.0f;               /* 当前连续占空比状态（0.0 ~ 1000.0‰） */
    float            err_prev        = 0.0f;               /* 上一拍误差 e[k-1]（L/min） */
    float            y_prev1         = 0.0f;               /* 上一拍实测流速 y[k-1]（L/min） */
    float            y_prev2         = 0.0f;               /* 上两拍实测流速 y[k-2]（L/min） */
    float            target_prev     = 0.0f;               /* 上一拍目标流速 sp[k-1]（用于增量前馈） */
    circ_pump_mode_t prev_run_mode   = CIRC_PUMP_MODE_OFF; /* 记录上一拍运行模式防切换瞬跳 */
    uint32_t         wave_elapsed_ms = 0U;                 /* 正弦造浪周期内已流逝毫秒数 */
    uint16_t         dry_run_ticks   = 0U;                 /* 满足干转条件的连续节拍计数 */

    (void)pvParameters;
    last_wake = xTaskGetTickCount();

    for (;;) {
        uint32_t         primask;
        circ_pump_mode_t mode;
        float            const_lpm;
        float            wave_base;
        float            wave_amp;
        uint32_t         wave_period_ms;
        float            kp;
        float            ki;
        float            kd;
        uint8_t          reset_req;
        float            flow_lpm;
        float            target_lpm;

        /* 1. 关中断原子拷贝当前模式、目标与增益，避免跨任务读写撕裂 */
        primask = __get_PRIMASK();
        __disable_irq();
        mode           = s_mode;
        const_lpm      = s_const_lpm;
        wave_base      = s_wave_base_lpm;
        wave_amp       = s_wave_amp_lpm;
        wave_period_ms = s_wave_period_ms;
        kp             = s_kp;
        ki             = s_ki;
        kd             = s_kd;
        reset_req      = s_pid_reset_req;
        s_pid_reset_req = 0U;
        __set_PRIMASK(primask);

        /* 2. 读取 M2 滤波后的实时流速（内部自带 500 ms 超时归零） */
        flow_lpm = bsp_flow_get_filtered_lpm();

        /* 3. OFF 模式直接清零 PWM 与内部状态，确保安全停机 */
        if (mode == CIRC_PUMP_MODE_OFF) {
            u_pwm_f         = 0.0f;
            err_prev        = 0.0f;
            y_prev1         = flow_lpm;
            y_prev2         = flow_lpm;
            target_prev     = 0.0f;
            prev_run_mode   = CIRC_PUMP_MODE_OFF;
            wave_elapsed_ms = 0U;
            dry_run_ticks   = 0U;
            s_active_sp_lpm = 0.0f;
            pump_pwm_apply(0U);
            vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PUMP_PID_PERIOD_MS));
            continue;
        }

        /* 若刚从 OFF 切入运行模式，执行无扰初始化消除首拍微分冲击 */
        if (reset_req != 0U) {
            u_pwm_f         = 0.0f;
            err_prev        = 0.0f;
            y_prev1         = flow_lpm;
            y_prev2         = flow_lpm;
            wave_elapsed_ms = 0U;
            dry_run_ticks   = 0U;
        }

        /* 4. 按当前模式计算本拍目标流速 target_lpm */
        if (mode == CIRC_PUMP_MODE_WAVE) {
            float phase = PUMP_TWO_PI_F * ((float)wave_elapsed_ms / (float)wave_period_ms);
            target_lpm  = wave_base + (wave_amp * sinf(phase));
            target_lpm  = pump_clamp_f(target_lpm, PUMP_WAVE_MIN_LPM, PUMP_TARGET_MAX_LPM);

            /* 用整数毫秒取模推进相位，长时运行无浮点累积漂移 */
            wave_elapsed_ms += PUMP_PID_PERIOD_MS;
            if (wave_elapsed_ms >= wave_period_ms) {
                wave_elapsed_ms -= wave_period_ms;
            }
        } else {
            target_lpm = pump_clamp_f(const_lpm, PUMP_TARGET_MIN_LPM, PUMP_TARGET_MAX_LPM);
        }

        if ((reset_req != 0U) || (mode != prev_run_mode)) {
            target_prev   = target_lpm;
            prev_run_mode = mode;
        }

        s_active_sp_lpm = target_lpm;

        /* 恒流模式目标设为 0 时按停泵处理 */
        if (target_lpm <= 0.01f) {
            u_pwm_f       = 0.0f;
            err_prev      = 0.0f;
            y_prev1       = flow_lpm;
            y_prev2       = flow_lpm;
            target_prev   = 0.0f;
            dry_run_ticks = 0U;
            pump_pwm_apply(0U);
            vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PUMP_PID_PERIOD_MS));
            continue;
        }

        /* 5. 造浪增量前馈 + 微分先行增量式 PID + 条件积分抗饱和 + 单拍斜坡限幅 */
        {
            float    err    = target_lpm - flow_lpm;
            float    ff_inc = (mode == CIRC_PUMP_MODE_WAVE)
                              ? (PUMP_WAVE_FF_GAIN * (target_lpm - target_prev))
                              : 0.0f;
            float    p_inc  = kp * (err - err_prev);
            float    i_inc  = ki * err;
            float    d_inc  = -kd * (flow_lpm - (2.0f * y_prev1) + y_prev2);
            float    du;
            uint16_t pwm_out;

            /* 条件积分抗饱和：输出已顶在物理边界且误差继续推向饱和时抑制积分项 */
            if (((u_pwm_f >= (float)PUMP_PWM_MAX_PERMILLE) && (err > 0.0f)) ||
                ((u_pwm_f <= (float)PUMP_PWM_MIN_PERMILLE) && (err < 0.0f))) {
                i_inc = 0.0f;
            }

            du = pump_clamp_f(ff_inc + p_inc + i_inc + d_inc,
                              -PUMP_PID_MAX_DU_PERMILLE,
                              PUMP_PID_MAX_DU_PERMILLE);

            u_pwm_f = pump_clamp_f(u_pwm_f + du,
                                   (float)PUMP_PWM_MIN_PERMILLE,
                                   (float)PUMP_PWM_MAX_PERMILLE);

            err_prev    = err;
            y_prev2     = y_prev1;
            y_prev1     = flow_lpm;
            target_prev = target_lpm;

            pwm_out = (uint16_t)(u_pwm_f + 0.5f);
            pump_pwm_apply(pwm_out);

            /* 6. 干转保护：PWM > 600‰ 且流速 < 0.3 L/min 连续 3 秒 -> 立刻停泵并上报系统事件 */
            if ((pwm_out > PUMP_DRY_RUN_PWM_THRESH) && (flow_lpm < PUMP_DRY_RUN_FLOW_THRESH)) {
                dry_run_ticks++;
                if (dry_run_ticks >= PUMP_DRY_RUN_LIMIT_TICKS) {
                    bsp_flow_diag_t fd;

                    pump_pwm_apply(0U);
                    u_pwm_f       = 0.0f;
                    dry_run_ticks = 0U;

                    primask = __get_PRIMASK();
                    __disable_irq();
                    s_mode          = CIRC_PUMP_MODE_OFF;
                    s_dry_run_latch = true;
                    s_active_sp_lpm = 0.0f;
                    __set_PRIMASK(primask);

                    printf("[循环泵 M3] 触发干转保护！(PWM>600‰ 且连续 3 秒流速<0.3 L/min)，已强制停泵\r\n");
                    bsp_flow_get_diag(&fd);
                    printf("[FLOW 诊断] pb7=%u chatter=%u edges=%lu short=%lu valid=%lu raw_dt=%luus acc_dt=%luus\r\n",
                           (unsigned int)fd.pin_level, (unsigned int)fd.in_chatter,
                           (unsigned long)fd.raw_edges, (unsigned long)fd.short_edges,
                           (unsigned long)fd.valid_pulses, (unsigned long)fd.last_raw_us,
                           (unsigned long)fd.last_acc_us);
                    (void)sys_post_async_event(ASYNC_EVENT_PUMP_DRY_RUN);
                }
            } else {
                dry_run_ticks = 0U;
            }
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PUMP_PID_PERIOD_MS));
    }
}

/*
 * 初始化流量计、TIM3_CH1 1 kHz PWM 并启动 50 ms PID 控制任务。
 */
void pump_pid_init(void)
{
    BaseType_t ret;

    if (s_pid_inited != 0U) {
        return;
    }

    bsp_flow_init();
    pump_pwm_hw_init();

    ret = xTaskCreate(pump_pid_task, "pump_pid", PUMP_PID_TASK_STACK_WORDS, NULL,
                      PUMP_PID_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        printf("[致命错误] 创建 pump_pid_task 失败\r\n");
        return;
    }

    s_pid_inited = 1U;
}

/*
 * 设置循环泵工作模式与目标流速（契约接口，实现 motor_can_if.h）。
 * 参数：mode=OFF/CONST/WAVE；target_lpm=恒流模式目标流速（L/min，自动限幅 0.0~1.0）。
 */
void circ_pump_set_mode(circ_pump_mode_t mode, float target_lpm)
{
    uint32_t         primask;
    circ_pump_mode_t prev_mode;
    float            clamped = pump_clamp_f(target_lpm, PUMP_TARGET_MIN_LPM, PUMP_TARGET_MAX_LPM);

    primask = __get_PRIMASK();
    __disable_irq();
    prev_mode   = s_mode;
    s_mode      = mode;
    s_const_lpm = clamped;
    if (mode == CIRC_PUMP_MODE_OFF) {
        s_pid_reset_req = 1U;
    } else if (prev_mode == CIRC_PUMP_MODE_OFF) {
        /* 从停机重新启动时清除干转锁存并复位 PID 内部状态 */
        s_dry_run_latch = false;
        s_pid_reset_req = 1U;
    }
    __set_PRIMASK(primask);

    /* 停机指令不等下一 50 ms 拍，立即写硬件寄存器关断 PWM */
    if (mode == CIRC_PUMP_MODE_OFF && s_pid_inited != 0U) {
        pump_pwm_apply(0U);
    }
}

/*
 * 配置正弦造浪参数（契约接口，实现 motor_can_if.h）。
 * 参数：base_lpm=基准流速(L/min)；amp_lpm=波动幅度(L/min)；period_ms=正弦周期(ms，1000~60000)。
 */
void circ_pump_set_wave_params(float base_lpm, float amp_lpm, uint32_t period_ms)
{
    uint32_t primask;
    float    base_c = pump_clamp_f(base_lpm, PUMP_WAVE_MIN_LPM, PUMP_TARGET_MAX_LPM);
    float    amp_c  = pump_clamp_f(amp_lpm, 0.0f, PUMP_TARGET_MAX_LPM);

    if (period_ms < PUMP_WAVE_PERIOD_MIN_MS) {
        period_ms = PUMP_WAVE_PERIOD_MIN_MS;
    } else if (period_ms > PUMP_WAVE_PERIOD_MAX_MS) {
        period_ms = PUMP_WAVE_PERIOD_MAX_MS;
    }

    primask = __get_PRIMASK();
    __disable_irq();
    s_wave_base_lpm  = base_c;
    s_wave_amp_lpm   = amp_c;
    s_wave_period_ms = period_ms;
    __set_PRIMASK(primask);
}

/*
 * 获取滤波后的循环泵实时流速（契约接口，单位：L/min）。
 */
float circ_pump_get_flow_lpm(void)
{
    return bsp_flow_get_filtered_lpm();
}

/*
 * 获取当前循环泵 PWM 占空比千分比（契约接口，0 ~ 1000‰）。
 */
uint16_t circ_pump_get_pwm_permille(void)
{
    return s_pwm_permille;
}

/*
 * 在线修改离散增量式 PID 增益（负值自动钳位为 0）。
 */
void pump_pid_set_gains(float kp, float ki, float kd)
{
    uint32_t primask;

    if (kp < 0.0f) {
        kp = 0.0f;
    }
    if (ki < 0.0f) {
        ki = 0.0f;
    }
    if (kd < 0.0f) {
        kd = 0.0f;
    }

    primask = __get_PRIMASK();
    __disable_irq();
    s_kp = kp;
    s_ki = ki;
    s_kd = kd;
    __set_PRIMASK(primask);
}

circ_pump_mode_t pump_pid_get_mode(void)
{
    return s_mode;
}

float pump_pid_get_target_lpm(void)
{
    return s_active_sp_lpm;
}

bool pump_pid_is_dry_run_latched(void)
{
    return s_dry_run_latch;
}

