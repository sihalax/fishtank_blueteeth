#ifndef BSP_SAFETY_IO_H
#define BSP_SAFETY_IO_H

#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    bool active;
    uint8_t differing_samples;
} bsp_safety_debounce_t;

/* Use one instance per input. Initialize the float as active (low water)
 * until five consecutive safe samples arrive. Normalize input polarity
 * before calling once every 10 ms. true means wet or low water. */
bool bsp_safety_debounce_sample(bsp_safety_debounce_t *input, bool raw_active);

void bsp_safety_io_init(void);
bool bsp_safety_raw_low(void);

#endif
