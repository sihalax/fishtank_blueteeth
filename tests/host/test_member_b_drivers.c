#include <math.h>
#include "unity.h"
#include "bsp_ds18b20.h"
#include "bsp_hcsr04.h"
#include "bsp_safety_io.h"
#include "bsp_tds.h"

void setUp(void) {}
void tearDown(void) {}

static void test_ds18b20_positive_and_negative(void)
{
    const uint8_t positive[9] = {0x91, 0x01, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x70};
    const uint8_t negative[9] = {0x5E, 0xFF, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x6A};
    float temperature;

    TEST_ASSERT_TRUE(bsp_ds18b20_decode_temperature(positive, &temperature));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 25.0625f, temperature);
    TEST_ASSERT_TRUE(bsp_ds18b20_decode_temperature(negative, &temperature));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -10.125f, temperature);
}

static void test_ds18b20_rejects_invalid_crc_and_empty_bus(void)
{
    const uint8_t corrupted[9] = {0x91, 0x01, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0x71};
    const uint8_t empty[9] = {0};
    float temperature = 23.0f;

    TEST_ASSERT_FALSE(bsp_ds18b20_decode_temperature(corrupted, &temperature));
    TEST_ASSERT_FALSE(bsp_ds18b20_decode_temperature(empty, &temperature));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 23.0f, temperature);
}

static void test_hcsr04_distance_and_wraparound(void)
{
    float cm;

    TEST_ASSERT_TRUE(bsp_hcsr04_decode_echo(1000U, 1580U, &cm));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, cm);
    TEST_ASSERT_TRUE(bsp_hcsr04_decode_echo(65500U, 544U, &cm));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, cm);
}

static void test_hcsr04_invalid_echo_and_timeout(void)
{
    float cm = 10.0f;

    TEST_ASSERT_FALSE(bsp_hcsr04_decode_echo(0, 50, &cm));
    TEST_ASSERT_FALSE(bsp_hcsr04_decode_echo(0, 24000, &cm));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, cm);
    TEST_ASSERT_FALSE(bsp_hcsr04_echo_timed_out(UINT32_MAX - 19U, 9U));
    TEST_ASSERT_TRUE(bsp_hcsr04_echo_timed_out(UINT32_MAX - 19U, 10U));
}

static void test_tds_temperature_compensates_voltage_before_polynomial(void)
{
    uint16_t samples[BSP_TDS_SAMPLE_COUNT];
    unsigned int i;

    for (i = 0; i < BSP_TDS_SAMPLE_COUNT; ++i)
        samples[i] = 2048U;

    TEST_ASSERT_FLOAT_WITHIN(0.05f, 658.95f, bsp_tds_calculate_ppm(samples, 25.0f, 1.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 521.16f, bsp_tds_calculate_ppm(samples, 35.0f, 1.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 925.65f, bsp_tds_calculate_ppm(samples, 15.0f, 1.0f));
}

static void test_tds_trims_outliers_and_rejects_invalid_samples(void)
{
    uint16_t samples[BSP_TDS_SAMPLE_COUNT];
    unsigned int i;

    for (i = 0; i < BSP_TDS_SAMPLE_COUNT; ++i)
        samples[i] = 2048U;
    for (i = 0; i < 4U; ++i) {
        samples[i] = 0U;
        samples[BSP_TDS_SAMPLE_COUNT - 1U - i] = 4095U;
    }
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 658.95f, bsp_tds_calculate_ppm(samples, 25.0f, 1.0f));
    TEST_ASSERT_TRUE(isnan(bsp_tds_calculate_ppm(samples, 25.0f, 0.0f)));
    samples[0] = 4096U;
    TEST_ASSERT_TRUE(isnan(bsp_tds_calculate_ppm(samples, 25.0f, 1.0f)));
}

static void test_safety_input_requires_five_consecutive_samples(void)
{
    bsp_safety_debounce_t input = {true, 0};
    unsigned int i;

    for (i = 0; i < 4U; ++i)
        TEST_ASSERT_TRUE(bsp_safety_debounce_sample(&input, false));
    TEST_ASSERT_TRUE(bsp_safety_debounce_sample(&input, true));
    for (i = 0; i < 4U; ++i)
        TEST_ASSERT_TRUE(bsp_safety_debounce_sample(&input, false));
    TEST_ASSERT_FALSE(bsp_safety_debounce_sample(&input, false));
    for (i = 0; i < 4U; ++i)
        TEST_ASSERT_FALSE(bsp_safety_debounce_sample(&input, true));
    TEST_ASSERT_TRUE(bsp_safety_debounce_sample(&input, true));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ds18b20_positive_and_negative);
    RUN_TEST(test_ds18b20_rejects_invalid_crc_and_empty_bus);
    RUN_TEST(test_hcsr04_distance_and_wraparound);
    RUN_TEST(test_hcsr04_invalid_echo_and_timeout);
    RUN_TEST(test_tds_temperature_compensates_voltage_before_polynomial);
    RUN_TEST(test_tds_trims_outliers_and_rejects_invalid_samples);
    RUN_TEST(test_safety_input_requires_five_consecutive_samples);
    return UNITY_END();
}
