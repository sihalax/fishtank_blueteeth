#ifndef BSP_HCSR04_H
#define BSP_HCSR04_H

#include <stdbool.h>
#include <stdint.h>

/* Captures use a 16-bit timer at 1 MHz. Valid readings are 2-400 cm. */
bool bsp_hcsr04_decode_echo(uint16_t rise, uint16_t fall, float *out_cm);

/* Call only while waiting for an echo. Both timestamps use the same ms clock. */
bool bsp_hcsr04_echo_timed_out(uint32_t triggered_at_ms, uint32_t now_ms);

void bsp_hcsr04_init(void);
void bsp_hcsr04_irq_handler(void);

#endif
