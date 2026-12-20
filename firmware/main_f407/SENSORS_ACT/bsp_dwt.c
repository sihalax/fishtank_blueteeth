#include "bsp_dwt.h"
#include "stm32f4xx.h"

void bsp_dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t bsp_dwt_now(void)
{
    return DWT->CYCCNT;
}

bool bsp_dwt_elapsed_us(uint32_t started, uint32_t duration_us)
{
    return (uint32_t)(bsp_dwt_now() - started) >=
           duration_us * (SystemCoreClock / 1000000U);
}

void bsp_delay_us(uint32_t us)
{
    uint32_t started = bsp_dwt_now();
    while (!bsp_dwt_elapsed_us(started, us))
    {
    }
}
