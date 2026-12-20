#include "bsp_actuators.h"
#include "bsp_board_b.h"
#include "bsp_ds18b20.h"
#include "bsp_dwt.h"
#include "bsp_hcsr04.h"
#include "bsp_safety_io.h"
#include "bsp_tds.h"

#if BSP_B_POWER_GPIO_ENABLED
/* Candidate pins on the V2 camera connector. Keep the camera disconnected. */
#define FILL_PIN GPIO_Pin_4
#define DRAIN_PIN GPIO_Pin_6
#define HEATER_PIN GPIO_Pin_4
static bool outputs_initialized;

static void write_heater(bool enabled)
{
    GPIO_WriteBit(GPIOE, HEATER_PIN,
                  enabled == (BSP_B_HEATER_ACTIVE_HIGH != 0) ? Bit_SET : Bit_RESET);
}
#endif

void bsp_actuators_init(void)
{
#if BSP_B_POWER_GPIO_ENABLED
    GPIO_InitTypeDef gpio;
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA | RCC_AHB1Periph_GPIOE, ENABLE);
    GPIO_ResetBits(GPIOA, FILL_PIN | DRAIN_PIN);
    write_heater(false);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = FILL_PIN | DRAIN_PIN;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    GPIO_Init(GPIOA, &gpio);
    gpio.GPIO_Pin = HEATER_PIN;
    GPIO_Init(GPIOE, &gpio);
    outputs_initialized = true;
#endif
}

void sensors_act_init(void)
{
    bsp_actuators_init();
    bsp_dwt_init();
    bsp_ds18b20_init();
    bsp_hcsr04_init();
    bsp_tds_init();
    bsp_safety_io_init();
}

app_err_t actuator_set_pump(pump_id_t pump, bool enabled)
{
    if (pump != PUMP_FILL && pump != PUMP_DRAIN)
    {
        return APP_ERR_INVALID_ARG;
    }
#if BSP_B_POWER_GPIO_ENABLED
    if (outputs_initialized)
    {
        GPIO_WriteBit(GPIOA, pump == PUMP_FILL ? FILL_PIN : DRAIN_PIN,
                      enabled ? Bit_SET : Bit_RESET);
        return APP_OK;
    }
#endif
    return enabled ? APP_ERR_INVALID_STATE : APP_OK;
}

app_err_t actuator_set_heater(bool enabled)
{
#if BSP_B_POWER_GPIO_ENABLED
    if (outputs_initialized)
    {
        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        if (enabled && (sensor_is_float_low() || bsp_safety_raw_low()))
        {
            write_heater(false);
            __set_PRIMASK(primask);
            return APP_ERR_INVALID_STATE;
        }
        write_heater(enabled);
        __set_PRIMASK(primask);
        return APP_OK;
    }
#endif
    return enabled ? APP_ERR_INVALID_STATE : APP_OK;
}
