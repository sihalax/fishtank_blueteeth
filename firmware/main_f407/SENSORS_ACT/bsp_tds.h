#ifndef BSP_TDS_H
#define BSP_TDS_H

#include <stdint.h>
#include <stdbool.h>

#define BSP_TDS_SAMPLE_COUNT 32U

/* Samples are a 32-point snapshot from a 12-bit ADC. Pass 25 C if the
 * temperature is unavailable, and use a calibration factor of 1 before
 * calibration. Returns NAN for invalid inputs. */
float bsp_tds_calculate_ppm(const uint16_t samples[BSP_TDS_SAMPLE_COUNT],
                            float temperature_c, float calibration_factor);

void bsp_tds_init(void);

/* Mean of the most recent DMA batch before filtering, for wiring diagnostics. */
bool bsp_tds_last_adc(uint16_t *out_counts);

#endif
