#include <stdio.h>
#include "bsp_test_uart.h"
#include "bsp_led.h"
#include "bsp_dwt.h"
#include "bsp_tds.h"
#include "bsp_board_b.h"
#include "bsp_safety_io.h"
#include "sensors_act_if.h"
#include "stm32f4xx_usart.h"

/* Send startup checkpoints without depending on printf or DWT. */
static void trace(const char *message)
{
    while (*message != '\0')
    {
        unsigned int attempts = 100000U;
        while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET)
        {
            if (--attempts == 0U)
            {
                return;
            }
        }
        USART_SendData(USART1, (uint8_t)*message++);
    }
}

#if defined(BSP_B_ACTUATOR_TEST_ENABLED) && BSP_B_ACTUATOR_TEST_ENABLED
/* Bench test only: connect logic analyzer probes, no powered loads. */
static void actuator_test_stop(void)
{
    (void)actuator_set_pump(PUMP_FILL, false);
    (void)actuator_set_pump(PUMP_DRAIN, false);
    (void)actuator_set_heater(false);
}

static void actuator_test_poll(bool have_temperature, float temp_c, bool wet, bool low)
{
    static bool pulse_active;
    static uint32_t pulse_started;
    static uint32_t pulse_duration_us;
    static uint16_t active_command;
    const char *heater_block_reason = NULL;

    if (low || bsp_safety_raw_low())
    {
        heater_block_reason = "low water";
    }
    else if (wet)
    {
        heater_block_reason = "leak detected";
    }
    else if (!have_temperature)
    {
        heater_block_reason = "temperature unavailable";
    }
    else if (temp_c >= 35.0f)
    {
        heater_block_reason = "temperature limit 35C";
    }

    if (pulse_active && active_command == 'H' && heater_block_reason != NULL)
    {
        actuator_test_stop();
        pulse_active = false;
        printf("Heater stopped: %s\r\n", heater_block_reason);
    }
    else if (pulse_active && bsp_dwt_elapsed_us(pulse_started, pulse_duration_us))
    {
        actuator_test_stop();
        pulse_active = false;
        trace("Output pulse finished\r\n");
    }

    if (USART_GetFlagStatus(USART1, USART_FLAG_RXNE) != RESET)
    {
        uint16_t command = USART_ReceiveData(USART1);
        app_err_t result;

        if (command != 'F' && command != 'D' && command != 'H' && command != 'X')
        {
            return;
        }
        actuator_test_stop();
        pulse_active = false;
        if (command == 'F')
        {
            result = actuator_set_pump(PUMP_FILL, true);
        }
        else if (command == 'D')
        {
            result = actuator_set_pump(PUMP_DRAIN, true);
        }
        else if (command == 'H')
        {
            if (heater_block_reason != NULL)
            {
                result = APP_ERR_INVALID_STATE;
                printf("Heater blocked: %s\r\n", heater_block_reason);
            }
            else
            {
                result = actuator_set_heater(true);
            }
        }
        else
        {
            result = APP_OK;
        }
        if (result == APP_OK && command != 'X')
        {
            /* The 20 s duration fits within a 32-bit DWT cycle interval at 168 MHz. */
            pulse_duration_us = command == 'H' ? 20000000U : 10000000U;
            pulse_started = bsp_dwt_now();
            active_command = command;
            pulse_active = true;
        }
        printf("cmd=%c status=%d fill=%u drain=%u heater=%u\r\n",
               (int)command, (int)result,
               (unsigned int)GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_4),
               (unsigned int)GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_6),
               (unsigned int)GPIO_ReadInputDataBit(GPIOE, GPIO_Pin_4));
    }
}
#endif

int main(void)
{
    uint32_t printed_at;
    float temp_c = 25.0f;
    float distance_cm = 0.0f;
    float ppm = 0.0f;
    app_err_t temp_status = APP_ERR_INVALID_STATE;
    app_err_t level_status = APP_ERR_INVALID_STATE;
    app_err_t tds_status = APP_ERR_INVALID_STATE;
    bool awaiting_temperature = false;
    bool have_temperature = false;
    bool wet;
    bool low;

    /* The V2 onboard buzzer is active high on PG7. Keep it silent in
     * the independent sensor test, before initializing any sensors. */
    {
        GPIO_InitTypeDef buzzer_gpio;
        RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOG, ENABLE);
        GPIO_ResetBits(GPIOG, GPIO_Pin_7);
        GPIO_StructInit(&buzzer_gpio);
        buzzer_gpio.GPIO_Pin = GPIO_Pin_7;
        buzzer_gpio.GPIO_Mode = GPIO_Mode_OUT;
        GPIO_Init(GPIOG, &buzzer_gpio);
    }
    bsp_led_init();
    bsp_led_on(BSP_LED_RED);
    SystemCoreClockUpdate();
    bsp_test_uart_init(115200U);
    trace("BOOT: main reached\r\n");

    sensors_act_init();
    printed_at = bsp_dwt_now();
    {
        unsigned int attempts = 1000U;
        while (bsp_dwt_now() == printed_at && --attempts != 0U)
        {
            __NOP();
        }
        if (attempts == 0U)
        {
            trace("BOOT: DWT counter stopped\r\n");
            for (;;)
            {
            }
        }
    }
    trace("BOOT: sensors initialized\r\n");
    bsp_led_off(BSP_LED_RED);
    bsp_led_on(BSP_LED_GREEN);
    printf("Member B self-test: ds18b20=%u, tds=%u, hcsr04=%u, safety_io=%u, power_gpio=%u\r\n",
           (unsigned int)BSP_B_DS18B20_ENABLED,
           (unsigned int)BSP_B_TDS_ENABLED,
           (unsigned int)BSP_B_HCSR04_ENABLED,
           (unsigned int)BSP_B_SAFETY_IO_ENABLED,
           (unsigned int)BSP_B_POWER_GPIO_ENABLED);
    printed_at = bsp_dwt_now();

#if defined(BSP_B_ACTUATOR_TEST_ENABLED) && BSP_B_ACTUATOR_TEST_ENABLED
    trace("BENCH ONLY: F=fill 10s D=drain 10s H=heater 20s X=all off\r\n");
#endif
    for (;;)
    {
        if (!awaiting_temperature)
        {
            app_err_t result = sensor_temp_request();
            awaiting_temperature = result == APP_OK;
            if (!awaiting_temperature)
            {
                temp_status = result;
                have_temperature = false;
            }
        }
        else
        {
            app_err_t result = sensor_temp_read_c(&temp_c);
            if (result != APP_ERR_INVALID_STATE)
            {
                awaiting_temperature = false;
                temp_status = result;
                have_temperature = result == APP_OK;
            }
        }

        {
            app_err_t result = sensor_level_read_cm(&distance_cm);
            if (result != APP_ERR_INVALID_STATE)
            {
                level_status = result;
            }
        }
        tds_status = sensor_tds_read_ppm(have_temperature ? temp_c : 25.0f, &ppm);
        wet = sensor_is_leaking();
        low = sensor_is_float_low();
#if defined(BSP_B_ACTUATOR_TEST_ENABLED) && BSP_B_ACTUATOR_TEST_ENABLED
        actuator_test_poll(have_temperature, temp_c, wet, low);
#endif

        if (bsp_dwt_elapsed_us(printed_at, 1000000U))
        {
            uint16_t adc_counts;
            printed_at = bsp_dwt_now();
            bsp_led_toggle(BSP_LED_GREEN);
            printf("temp=%d,%.2f level=%d,%.2f tds=%d,%.2f fallback25=%u wet=%u low=%u",
                   (int)temp_status, (double)temp_c,
                   (int)level_status, (double)distance_cm,
                   (int)tds_status, (double)ppm,
                   (unsigned int)!have_temperature, (unsigned int)wet, (unsigned int)low);
            if (bsp_tds_last_adc(&adc_counts))
            {
                unsigned int adc_mv = (unsigned int)(((uint32_t)adc_counts * 3300U + 2047U) / 4095U);
                printf(" adc=%u/4095 adc_mV=%u", (unsigned int)adc_counts, adc_mv);
            }
            printf(" buzz_odr=%u buzz_idr=%u",
                   (unsigned int)GPIO_ReadOutputDataBit(GPIOG, GPIO_Pin_7),
                   (unsigned int)GPIO_ReadInputDataBit(GPIOG, GPIO_Pin_7));
#if defined(BSP_B_ACTUATOR_TEST_ENABLED) && BSP_B_ACTUATOR_TEST_ENABLED
            printf(" fill=%u drain=%u heater=%u",
                   (unsigned int)GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_4),
                   (unsigned int)GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_6),
                   (unsigned int)GPIO_ReadInputDataBit(GPIOE, GPIO_Pin_4));
#endif
            trace("\r\n");
        }
        bsp_delay_us(10000U);
    }
}
