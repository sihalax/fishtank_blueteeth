#include "bsp_ds18b20.h"

static uint8_t scratchpad_crc(const uint8_t *bytes)
{
    uint8_t crc = 0;
    unsigned int index;
    unsigned int bit;

    for (index = 0; index < BSP_DS18B20_SCRATCHPAD_SIZE - 1U; ++index)
    {
        crc ^= bytes[index];
        for (bit = 0; bit < 8U; ++bit)
        {
            crc = (uint8_t)((crc >> 1) ^ ((crc & 1U) ? 0x8CU : 0U));
        }
    }
    return crc;
}

bool bsp_ds18b20_decode_temperature(
    const uint8_t scratchpad[BSP_DS18B20_SCRATCHPAD_SIZE], float *out_c)
{
    int32_t raw_temperature;

    /* The configuration register must indicate 12-bit resolution and
     * retain its fixed bits. This also rejects an all-zero bus response. */
    if (!scratchpad || !out_c || scratchpad[4] != 0x7FU ||
        scratchpad_crc(scratchpad) != scratchpad[8])
    {
        return false;
    }

    raw_temperature = ((int32_t)scratchpad[1] << 8) | scratchpad[0];
    if (raw_temperature >= 32768)
    {
        raw_temperature -= 65536;
    }
    if (raw_temperature < -55 * 16 || raw_temperature > 125 * 16)
    {
        return false;
    }
    *out_c = raw_temperature / 16.0f;
    return true;
}

#include "../IF/sensors_act_if.h"
#include "bsp_board_b.h"
#include "bsp_dwt.h"

#if BSP_B_DS18B20_ENABLED
/* EmbedFire F407 V2 J5: PE3, with a 10 kOhm board pull-up. */
#define DQ_PIN GPIO_Pin_3
static bool converting;
static uint32_t conversion_started;

static bool one_wire_reset(void)
{
    bool present;
    uint32_t primask;

    GPIO_ResetBits(GPIOE, DQ_PIN);
    bsp_delay_us(480);
    primask = __get_PRIMASK();
    __disable_irq();
    GPIO_SetBits(GPIOE, DQ_PIN);
    bsp_delay_us(70);
    present = GPIO_ReadInputDataBit(GPIOE, DQ_PIN) == Bit_RESET;
    __set_PRIMASK(primask);
    bsp_delay_us(410);
    return present && GPIO_ReadInputDataBit(GPIOE, DQ_PIN) == Bit_SET;
}

static void one_wire_write(uint8_t value)
{
    unsigned int bit;
    for (bit = 0; bit < 8U; ++bit)
    {
        uint32_t primask = __get_PRIMASK();
        bool high = (value & 1U) != 0U;
        __disable_irq();
        GPIO_ResetBits(GPIOE, DQ_PIN);
        bsp_delay_us(high ? 6U : 60U);
        GPIO_SetBits(GPIOE, DQ_PIN);
        bsp_delay_us(high ? 64U : 10U);
        __set_PRIMASK(primask);
        value >>= 1;
    }
}

static uint8_t one_wire_read(void)
{
    uint8_t value = 0;
    unsigned int bit;
    for (bit = 0; bit < 8U; ++bit)
    {
        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        GPIO_ResetBits(GPIOE, DQ_PIN);
        bsp_delay_us(3);
        GPIO_SetBits(GPIOE, DQ_PIN);
        bsp_delay_us(10);
        if (GPIO_ReadInputDataBit(GPIOE, DQ_PIN) == Bit_SET)
        {
            value |= (uint8_t)(1U << bit);
        }
        __set_PRIMASK(primask);
        bsp_delay_us(55);
    }
    return value;
}
#endif

void bsp_ds18b20_init(void)
{
#if BSP_B_DS18B20_ENABLED
    GPIO_InitTypeDef gpio;
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOE, ENABLE);
    GPIO_SetBits(GPIOE, DQ_PIN);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = DQ_PIN;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_OType = GPIO_OType_OD;
    GPIO_Init(GPIOE, &gpio);
    converting = false;
#endif
}

app_err_t sensor_temp_request(void)
{
#if BSP_B_DS18B20_ENABLED
    if (converting)
    {
        return APP_ERR_INVALID_STATE;
    }
    if (!one_wire_reset())
    {
        return APP_ERR_NOT_FOUND;
    }
    one_wire_write(0xCC);
    one_wire_write(0x44);
    conversion_started = bsp_dwt_now();
    converting = true;
    return APP_OK;
#else
    return APP_ERR_INVALID_STATE;
#endif
}

app_err_t sensor_temp_read_c(float *out_c)
{
#if BSP_B_DS18B20_ENABLED
    uint8_t data[BSP_DS18B20_SCRATCHPAD_SIZE];
    unsigned int index;
    float temperature;
#endif
    if (!out_c)
    {
        return APP_ERR_INVALID_ARG;
    }
#if BSP_B_DS18B20_ENABLED
    if (!converting || !bsp_dwt_elapsed_us(conversion_started, 750000U))
    {
        return APP_ERR_INVALID_STATE;
    }
    converting = false;
    if (!one_wire_reset())
    {
        return APP_ERR_NOT_FOUND;
    }
    one_wire_write(0xCC);
    one_wire_write(0xBE);
    for (index = 0; index < sizeof(data); ++index)
    {
        data[index] = one_wire_read();
    }
    if (scratchpad_crc(data) != data[8])
    {
        return APP_ERR_INVALID_CRC;
    }
    if (!bsp_ds18b20_decode_temperature(data, &temperature) || temperature == 85.0f)
    {
        return APP_ERR_INVALID_RESPONSE;
    }
    *out_c = temperature;
    return APP_OK;
#else
    return APP_ERR_INVALID_STATE;
#endif
}
