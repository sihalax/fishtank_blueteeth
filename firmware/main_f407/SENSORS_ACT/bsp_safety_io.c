#include "bsp_safety_io.h"

#define DEBOUNCE_SAMPLES 5U

bool bsp_safety_debounce_sample(bsp_safety_debounce_t *input, bool raw_active)
{
    if (raw_active == input->active)
    {
        input->differing_samples = 0;
    }
    else if (++input->differing_samples == DEBOUNCE_SAMPLES)
    {
        input->active = raw_active;
        input->differing_samples = 0;
    }
    return input->active;
}

#include "../IF/sensors_act_if.h"
#include "bsp_board_b.h"
#include "bsp_dwt.h"
#include "bsp_actuators.h"

#if BSP_B_SAFETY_IO_ENABLED
static bsp_safety_debounce_t leak;
static bsp_safety_debounce_t water;
static uint32_t last_sample;

bool bsp_safety_raw_low(void)
{
    return GPIO_ReadInputDataBit(GPIOC, GPIO_Pin_2) == Bit_RESET;
}

static void sample_inputs(void)
{
    /* The sensor task and heater control task may both read these inputs. */
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (bsp_safety_raw_low())
    {
        (void)actuator_set_heater(false);
    }
    if (bsp_dwt_elapsed_us(last_sample, 10000U))
    {
        last_sample = bsp_dwt_now();
        bsp_safety_debounce_sample(&leak,
            GPIO_ReadInputDataBit(GPIOB, GPIO_Pin_0) == Bit_RESET);
        bsp_safety_debounce_sample(&water, bsp_safety_raw_low());
    }
    __set_PRIMASK(primask);
}
#else
bool bsp_safety_raw_low(void)
{
    return true;
}
#endif

void bsp_safety_io_init(void)
{
#if BSP_B_SAFETY_IO_ENABLED
    GPIO_InitTypeDef gpio;
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB | RCC_AHB1Periph_GPIOC, ENABLE);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_Pin_0;
    gpio.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(GPIOB, &gpio);
    gpio.GPIO_Pin = GPIO_Pin_2;
    gpio.GPIO_PuPd = GPIO_PuPd_DOWN;
    GPIO_Init(GPIOC, &gpio);
    leak.active = false;
    leak.differing_samples = 0;
    water.active = true;
    water.differing_samples = 0;
    last_sample = bsp_dwt_now();
#endif
}

bool sensor_is_leaking(void)
{
#if BSP_B_SAFETY_IO_ENABLED
    sample_inputs();
    return leak.active;
#else
    return false;
#endif
}

bool sensor_is_float_low(void)
{
#if BSP_B_SAFETY_IO_ENABLED
    sample_inputs();
    return water.active;
#else
    return true;
#endif
}
