#ifndef BSP_DS18B20_H
#define BSP_DS18B20_H

#include <stdbool.h>
#include <stdint.h>

#define BSP_DS18B20_SCRATCHPAD_SIZE 9U

/* Call after a 12-bit conversion completes. On failure, out_c is unchanged. */
bool bsp_ds18b20_decode_temperature(
    const uint8_t scratchpad[BSP_DS18B20_SCRATCHPAD_SIZE], float *out_c);

void bsp_ds18b20_init(void);

#endif
