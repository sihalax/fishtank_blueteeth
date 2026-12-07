#include "bsp_led.h"

static uint16_t led_pin(bsp_led_id_t led)
{
    switch (led) {
        case BSP_LED_RED:
            return GPIO_Pin_6;
        case BSP_LED_GREEN:
            return GPIO_Pin_7;
        case BSP_LED_BLUE:
        default:
            return GPIO_Pin_8;
    }
}

void bsp_led_init(void)
{
    GPIO_InitTypeDef gpio;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOF, ENABLE);

    gpio.GPIO_Pin = GPIO_Pin_6 | GPIO_Pin_7 | GPIO_Pin_8;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIOF, &gpio);

    /* 默认熄灭（共阳接法高电平熄灭，待上板确认有效电平） */
    GPIO_SetBits(GPIOF, GPIO_Pin_6 | GPIO_Pin_7 | GPIO_Pin_8);
}

void bsp_led_on(bsp_led_id_t led)
{
    GPIO_ResetBits(GPIOF, led_pin(led));
}

void bsp_led_off(bsp_led_id_t led)
{
    GPIO_SetBits(GPIOF, led_pin(led));
}

void bsp_led_toggle(bsp_led_id_t led)
{
    GPIO_ToggleBits(GPIOF, led_pin(led));
}
