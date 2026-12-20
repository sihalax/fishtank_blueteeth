#include "bsp_hcsr04.h"

#define US_PER_CM 58U
#define ECHO_TIMEOUT_MS 30U

bool bsp_hcsr04_decode_echo(uint16_t rise, uint16_t fall, float *out_cm)
{
    uint16_t width_us = (uint16_t)(fall - rise);

    if (!out_cm || width_us < 2U * US_PER_CM || width_us > 400U * US_PER_CM)
    {
        return false;
    }
    *out_cm = (float)width_us / US_PER_CM;
    return true;
}

bool bsp_hcsr04_echo_timed_out(uint32_t triggered_at_ms, uint32_t now_ms)
{
    return (uint32_t)(now_ms - triggered_at_ms) >= ECHO_TIMEOUT_MS;
}

#include "../IF/sensors_act_if.h"
#include "bsp_board_b.h"
#include "bsp_dwt.h"

#if BSP_B_HCSR04_ENABLED
#define FILTER_SIZE 5U
#define TRIG_PIN GPIO_Pin_7
typedef enum { ECHO_IDLE, ECHO_RISE, ECHO_FALL, ECHO_DONE } echo_state_t;

static volatile echo_state_t echo_state;
static volatile uint16_t rise_count;
static volatile uint16_t fall_count;
static volatile uint32_t echo_finished;
static uint32_t last_trigger;
static bool triggered;
static bool configured;
static float history[FILTER_SIZE];
static unsigned int history_count;
static unsigned int history_next;

static void capture_edge(uint16_t polarity)
{
    TIM_OC1PolarityConfig(TIM4, polarity);
}

void bsp_hcsr04_irq_handler(void)
{
    uint16_t count;

    if (TIM_GetITStatus(TIM4, TIM_IT_CC1) == RESET)
    {
        return;
    }
    count = TIM_GetCapture1(TIM4);
    TIM_ClearITPendingBit(TIM4, TIM_IT_CC1);
    if (echo_state == ECHO_RISE)
    {
        rise_count = count;
        echo_state = ECHO_FALL;
        capture_edge(TIM_ICPolarity_Falling);
    }
    else if (echo_state == ECHO_FALL)
    {
        fall_count = count;
        echo_finished = bsp_dwt_now();
        echo_state = ECHO_DONE;
        TIM_ITConfig(TIM4, TIM_IT_CC1, DISABLE);
    }
}

#if BSP_B_TIM4_OWNS_IRQ
void TIM4_IRQHandler(void)
{
    bsp_hcsr04_irq_handler();
}
#endif

static float filtered_distance(float cm)
{
    float sorted[FILTER_SIZE];
    unsigned int index;

    history[history_next] = cm;
    history_next = (history_next + 1U) % FILTER_SIZE;
    if (history_count < FILTER_SIZE)
    {
        ++history_count;
    }
    for (index = 0; index < history_count; ++index)
    {
        unsigned int position = index;
        while (position > 0U && sorted[position - 1U] > history[index])
        {
            sorted[position] = sorted[position - 1U];
            --position;
        }
        sorted[position] = history[index];
    }
    if ((history_count & 1U) == 0U)
    {
        return (sorted[history_count / 2U - 1U] + sorted[history_count / 2U]) * 0.5f;
    }
    return sorted[history_count / 2U];
}
#endif

void bsp_hcsr04_init(void)
{
#if BSP_B_HCSR04_ENABLED
    GPIO_InitTypeDef gpio;
    TIM_ICInitTypeDef capture;
    TIM_TimeBaseInitTypeDef timer;
    RCC_ClocksTypeDef clocks;
    uint32_t timer_hz;

    configured = false;
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB | RCC_AHB1Periph_GPIOC, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM4, ENABLE);
    RCC_GetClocksFreq(&clocks);
    timer_hz = clocks.PCLK1_Frequency;
    if (clocks.PCLK1_Frequency != clocks.HCLK_Frequency)
    {
        timer_hz *= 2U;
    }
    if (timer_hz < 1000000U || timer_hz % 1000000U != 0U)
    {
        return;
    }

    GPIO_ResetBits(GPIOC, TRIG_PIN);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = TRIG_PIN;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    GPIO_Init(GPIOC, &gpio);
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource6, GPIO_AF_TIM4);
    gpio.GPIO_Pin = GPIO_Pin_6;
    gpio.GPIO_Mode = GPIO_Mode_AF;
    GPIO_Init(GPIOB, &gpio);

    TIM_ITConfig(TIM4, TIM_IT_CC1, DISABLE);
    if ((TIM4->CR1 & TIM_CR1_CEN) == 0U)
    {
        TIM_TimeBaseStructInit(&timer);
        timer.TIM_Prescaler = (uint16_t)(timer_hz / 1000000U - 1U);
        timer.TIM_Period = UINT16_MAX;
        TIM_TimeBaseInit(TIM4, &timer);
    }
    else if (TIM4->PSC != timer_hz / 1000000U - 1U || TIM4->ARR != UINT16_MAX)
    {
        return;
    }

    TIM_ICStructInit(&capture);
    capture.TIM_Channel = TIM_Channel_1;
    capture.TIM_ICFilter = 2U;
    TIM_ICInit(TIM4, &capture);
    TIM_ClearITPendingBit(TIM4, TIM_IT_CC1);
    echo_state = ECHO_IDLE;
    triggered = false;
    history_count = 0;
    history_next = 0;
    NVIC_SetPriority(TIM4_IRQn, 6U);
    NVIC_EnableIRQ(TIM4_IRQn);
    TIM_Cmd(TIM4, ENABLE);
    configured = true;
#endif
}

app_err_t sensor_level_read_cm(float *out_cm)
{
    if (!out_cm)
    {
        return APP_ERR_INVALID_ARG;
    }
#if BSP_B_HCSR04_ENABLED
    if (configured)
    {
        app_err_t result = APP_ERR_INVALID_STATE;
        uint32_t primask = __get_PRIMASK();
        __disable_irq();

        if (echo_state == ECHO_DONE)
        {
            float cm;
            if ((uint32_t)(echo_finished - last_trigger) >=
                30000U * (SystemCoreClock / 1000000U))
            {
                result = APP_ERR_TIMEOUT;
            }
            else if (bsp_hcsr04_decode_echo(rise_count, fall_count, &cm))
            {
                *out_cm = filtered_distance(cm);
                result = APP_OK;
            }
            else
            {
                result = APP_ERR_INVALID_RESPONSE;
            }
            echo_state = ECHO_IDLE;
        }
        else if (echo_state != ECHO_IDLE && bsp_dwt_elapsed_us(last_trigger, 30000U))
        {
            TIM_ITConfig(TIM4, TIM_IT_CC1, DISABLE);
            echo_state = ECHO_IDLE;
            result = APP_ERR_TIMEOUT;
        }

        if (echo_state == ECHO_IDLE &&
            (!triggered || bsp_dwt_elapsed_us(last_trigger, 60000U)))
        {
            capture_edge(TIM_ICPolarity_Rising);
            TIM_ClearITPendingBit(TIM4, TIM_IT_CC1);
            echo_state = ECHO_RISE;
            triggered = true;
            last_trigger = bsp_dwt_now();
            TIM_ITConfig(TIM4, TIM_IT_CC1, ENABLE);
            __set_PRIMASK(primask);
            GPIO_SetBits(GPIOC, TRIG_PIN);
            bsp_delay_us(12);
            GPIO_ResetBits(GPIOC, TRIG_PIN);
        }
        else
        {
            __set_PRIMASK(primask);
        }
        return result;
    }
#endif
    return APP_ERR_INVALID_STATE;
}
