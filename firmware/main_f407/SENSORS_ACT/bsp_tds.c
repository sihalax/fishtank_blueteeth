#include "bsp_tds.h"

#include <math.h>

#define ADC_FULL_SCALE 4095U
#define TRIM_COUNT 4U

float bsp_tds_calculate_ppm(const uint16_t samples[BSP_TDS_SAMPLE_COUNT],
                            float temperature_c, float calibration_factor)
{
    uint16_t sorted[BSP_TDS_SAMPLE_COUNT];
    uint32_t sum = 0;
    unsigned int index;
    float voltage;
    float compensated_voltage;
    float compensation = 1.0f + 0.02f * (temperature_c - 25.0f);

    if (!samples || !isfinite(compensation) || compensation <= 0.0f ||
        !isfinite(calibration_factor) || calibration_factor <= 0.0f)
    {
        return NAN;
    }

    for (index = 0; index < BSP_TDS_SAMPLE_COUNT; ++index)
    {
        uint16_t sample = samples[index];
        unsigned int position = index;

        if (sample > ADC_FULL_SCALE)
        {
            return NAN;
        }
        while (position > 0U && sorted[position - 1U] > sample)
        {
            sorted[position] = sorted[position - 1U];
            --position;
        }
        sorted[position] = sample;
    }

    for (index = TRIM_COUNT; index < BSP_TDS_SAMPLE_COUNT - TRIM_COUNT; ++index)
    {
        sum += sorted[index];
    }

    voltage = ((float)sum / (BSP_TDS_SAMPLE_COUNT - 2U * TRIM_COUNT)) *
              (3.3f / ADC_FULL_SCALE);
    /* The module polynomial expects voltage normalized to 25 C. */
    compensated_voltage = voltage / compensation;
    return ((133.42f * compensated_voltage - 255.86f) * compensated_voltage + 857.39f) *
           compensated_voltage * 0.5f * calibration_factor;
}

#include "../IF/sensors_act_if.h"
#include "bsp_board_b.h"

#if BSP_B_TDS_ENABLED
static volatile uint16_t samples_dma[BSP_TDS_SAMPLE_COUNT];
static uint16_t last_adc_mean;
static bool have_adc_mean;

static void start_batch(void)
{
    DMA_ClearFlag(DMA2_Stream0, DMA_FLAG_FEIF0 | DMA_FLAG_DMEIF0 |
                  DMA_FLAG_TEIF0 | DMA_FLAG_HTIF0 | DMA_FLAG_TCIF0);
    DMA_SetCurrDataCounter(DMA2_Stream0, BSP_TDS_SAMPLE_COUNT);
    ADC_ClearFlag(ADC1, ADC_FLAG_OVR);
    DMA_Cmd(DMA2_Stream0, ENABLE);
    ADC_Cmd(ADC1, ENABLE);
    ADC_SoftwareStartConv(ADC1);
}
#endif

bool bsp_tds_last_adc(uint16_t *out_counts)
{
#if BSP_B_TDS_ENABLED
    if (out_counts && have_adc_mean)
    {
        *out_counts = last_adc_mean;
        return true;
    }
#else
    (void)out_counts;
#endif
    return false;
}

void bsp_tds_init(void)
{
#if BSP_B_TDS_ENABLED
    GPIO_InitTypeDef gpio;
    DMA_InitTypeDef dma;
    ADC_InitTypeDef adc;
    ADC_CommonInitTypeDef common;
    have_adc_mean = false;
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA | RCC_AHB1Periph_DMA2, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_ADC1, ENABLE);

    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_Pin_5;
    gpio.GPIO_Mode = GPIO_Mode_AN;
    GPIO_Init(GPIOA, &gpio);

    DMA_StructInit(&dma);
    dma.DMA_Channel = DMA_Channel_0;
    dma.DMA_PeripheralBaseAddr = (uint32_t)(uintptr_t)&ADC1->DR;
    dma.DMA_Memory0BaseAddr = (uint32_t)(uintptr_t)samples_dma;
    dma.DMA_BufferSize = BSP_TDS_SAMPLE_COUNT;
    dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
    dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
    dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
    DMA_Init(DMA2_Stream0, &dma);

    ADC_CommonStructInit(&common);
    common.ADC_Prescaler = ADC_Prescaler_Div4;
    ADC_CommonInit(&common);
    ADC_StructInit(&adc);
    adc.ADC_ContinuousConvMode = ENABLE;
    ADC_Init(ADC1, &adc);
    ADC_RegularChannelConfig(ADC1, ADC_Channel_5, 1, ADC_SampleTime_480Cycles);
    ADC_DMARequestAfterLastTransferCmd(ADC1, ENABLE);
    ADC_DMACmd(ADC1, ENABLE);
    start_batch();
#endif
}

app_err_t sensor_tds_read_ppm(float temp_c, float *out_ppm)
{
    if (!out_ppm)
    {
        return APP_ERR_INVALID_ARG;
    }
#if BSP_B_TDS_ENABLED
    {
        uint16_t samples[BSP_TDS_SAMPLE_COUNT];
        uint32_t sum = 0U;
        unsigned int index;
        float ppm;
        if (DMA_GetFlagStatus(DMA2_Stream0, DMA_FLAG_TEIF0) != RESET ||
            DMA_GetFlagStatus(DMA2_Stream0, DMA_FLAG_DMEIF0) != RESET ||
            DMA_GetFlagStatus(DMA2_Stream0, DMA_FLAG_FEIF0) != RESET)
        {
            ADC_Cmd(ADC1, DISABLE);
            DMA_Cmd(DMA2_Stream0, DISABLE);
            if (DMA_GetCmdStatus(DMA2_Stream0) == DISABLE)
            {
                start_batch();
            }
            return APP_FAIL;
        }
        if (DMA_GetFlagStatus(DMA2_Stream0, DMA_FLAG_TCIF0) == RESET ||
            DMA_GetCmdStatus(DMA2_Stream0) != DISABLE)
        {
            return APP_ERR_INVALID_STATE;
        }
        ADC_Cmd(ADC1, DISABLE);
        for (index = 0; index < BSP_TDS_SAMPLE_COUNT; ++index)
        {
            samples[index] = samples_dma[index];
            sum += samples[index];
        }
        start_batch();
        last_adc_mean = (uint16_t)((sum + BSP_TDS_SAMPLE_COUNT / 2U) / BSP_TDS_SAMPLE_COUNT);
        have_adc_mean = true;
        ppm = bsp_tds_calculate_ppm(samples, isfinite(temp_c) ? temp_c : 25.0f, 1.0f);
        if (!isfinite(ppm))
        {
            return APP_ERR_INVALID_RESPONSE;
        }
        *out_ppm = ppm;
        return APP_OK;
    }
#else
    (void)temp_c;
    return APP_ERR_INVALID_STATE;
#endif
}
