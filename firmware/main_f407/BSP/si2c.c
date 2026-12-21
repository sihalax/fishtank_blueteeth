#include "si2c.h"

#include <stddef.h>
#include "stm32f4xx.h"

/*
 * 通用软件模拟 I2C 驱动（野火 F407 霸天虎板载 AT24C02 引脚：PB8=SCL, PB9=SDA）。
 * 采用开漏输出 + 内部上拉，读写全程不切换 GPIO 方向；
 * 微秒延时采用 Cortex-M4 内核 DWT->CYCCNT，不关中断、不占定时器、回绕安全。
 */

 /* 读写时序延时（微秒）：可调大点以兼容慢速从机，过小可能导致总线错误 */
#define SI2C_DELAY_US    5U
/* 引脚定义（换引脚只需改这 4 行） */
#define SI2C_GPIO_CLK   RCC_AHB1Periph_GPIOB
#define SI2C_GPIO_PORT  GPIOB
#define SI2C_SCL_PIN    GPIO_Pin_8
#define SI2C_SDA_PIN    GPIO_Pin_9

/* 开漏模式原子操作：写 1 释放总线（由上拉拉高），可直接读 IDR 获取真实电平 */
#define SCL_H()         GPIO_SetBits(SI2C_GPIO_PORT, SI2C_SCL_PIN)
#define SCL_L()         GPIO_ResetBits(SI2C_GPIO_PORT, SI2C_SCL_PIN)
#define SDA_H()         GPIO_SetBits(SI2C_GPIO_PORT, SI2C_SDA_PIN)
#define SDA_L()         GPIO_ResetBits(SI2C_GPIO_PORT, SI2C_SDA_PIN)
#define SDA_READ()      ((uint8_t)GPIO_ReadInputDataBit(SI2C_GPIO_PORT, SI2C_SDA_PIN))

/* 使能 Cortex-M4 DWT 周期计数器（只开使能、不清零，与 bsp_dwt 完全兼容） */
static void si2c_dwt_enable(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;
}

/* 基于 DWT->CYCCNT 的微秒延时（不关中断、允许 RTOS 抢占、32 位回绕安全） */
static void si2c_delay_us(uint32_t us)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t ticks = us * (SystemCoreClock / 1000000U);

    while ((uint32_t)(DWT->CYCCNT - start) < ticks) {
    }
}

void si2c_init(void)
{
    GPIO_InitTypeDef gpio;

    si2c_dwt_enable();

    RCC_AHB1PeriphClockCmd(SI2C_GPIO_CLK, ENABLE);

    gpio.GPIO_Pin   = SI2C_SCL_PIN | SI2C_SDA_PIN;
    gpio.GPIO_Mode  = GPIO_Mode_OUT;
    gpio.GPIO_OType = GPIO_OType_OD;       /* 开漏输出：读写全程无需切换模式 */
    gpio.GPIO_PuPd  = GPIO_PuPd_UP;        /* 内部上拉（板载外接上拉时亦兼容） */
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(SI2C_GPIO_PORT, &gpio);

    /* 空闲状态释放总线（SCL=1, SDA=1） */
    SCL_H();
    SDA_H();
    si2c_delay_us(SI2C_DELAY_US);
}

void si2c_start(void)
{
    /* 起始信号：SCL 高电平时，SDA 由高变低 */
    SDA_H();
    SCL_H();
    si2c_delay_us(SI2C_DELAY_US);
    SDA_L();
    si2c_delay_us(SI2C_DELAY_US);
    SCL_L();
    si2c_delay_us(SI2C_DELAY_US);
}

void si2c_stop(void)
{
    /* 停止信号：SCL 高电平时，SDA 由低变高 */
    SCL_L();
    SDA_L();
    si2c_delay_us(SI2C_DELAY_US);
    SCL_H();
    si2c_delay_us(SI2C_DELAY_US);
    SDA_H();
    si2c_delay_us(SI2C_DELAY_US);
}

uint8_t si2c_write_byte(uint8_t data)
{
    uint8_t i;
    uint8_t ack;

    /* 高位先行发送 8 bit */
    for (i = 0U; i < 8U; i++) {
        SCL_L();
        if ((data & 0x80U) != 0U) {
            SDA_H();
        } else {
            SDA_L();
        }
        data <<= 1U;
        si2c_delay_us(SI2C_DELAY_US);

        SCL_H();
        si2c_delay_us(SI2C_DELAY_US);
        SCL_L();
    }

    /* 第 9 个时钟周期：释放 SDA，读取从机 ACK（0=应答，1=无应答） */
    SDA_H();
    si2c_delay_us(SI2C_DELAY_US);
    SCL_H();
    si2c_delay_us(SI2C_DELAY_US);
    ack = SDA_READ();
    SCL_L();
    si2c_delay_us(SI2C_DELAY_US);

    return ack;
}

uint8_t si2c_read_byte(uint8_t send_ack)
{
    uint8_t i;
    uint8_t data = 0U;

    /* 释放 SDA，让从机驱动数据线 */
    SDA_H();
    for (i = 0U; i < 8U; i++) {
        SCL_L();
        si2c_delay_us(SI2C_DELAY_US);
        SCL_H();
        si2c_delay_us(SI2C_DELAY_US);
        data = (uint8_t)((data << 1U) | SDA_READ());
        SCL_L();
    }

    /* 第 9 个时钟周期：主机回复 ACK(0) 或 NACK(1) */
    if (send_ack != 0U) {
        SDA_L();  /* ACK：还要继续读 */
    } else {
        SDA_H();  /* NACK：最后一个字节，停止读 */
    }
    si2c_delay_us(SI2C_DELAY_US);
    SCL_H();
    si2c_delay_us(SI2C_DELAY_US);
    SCL_L();
    SDA_H();      /* 释放总线 */
    si2c_delay_us(SI2C_DELAY_US);

    return data;
}

uint8_t si2c_mem_write_byte(uint8_t dev_addr_7bit, uint8_t mem_addr, uint8_t data)
{
    si2c_start();
    if (si2c_write_byte((uint8_t)((dev_addr_7bit << 1U) | 0x00U)) != 0U) {
        si2c_stop();
        return 1U;
    }
    if (si2c_write_byte(mem_addr) != 0U) {
        si2c_stop();
        return 1U;
    }
    if (si2c_write_byte(data) != 0U) {
        si2c_stop();
        return 1U;
    }
    si2c_stop();
    return 0U;
}

uint8_t si2c_mem_read_buf(uint8_t dev_addr_7bit, uint8_t mem_addr,
                          uint8_t *buf, uint16_t len)
{
    uint16_t i;

    if (buf == NULL || len == 0U) {
        return 1U;
    }

    /* 先伪写指定起始内存地址 */
    si2c_start();
    if (si2c_write_byte((uint8_t)((dev_addr_7bit << 1U) | 0x00U)) != 0U) {
        si2c_stop();
        return 1U;
    }
    if (si2c_write_byte(mem_addr) != 0U) {
        si2c_stop();
        return 1U;
    }

    /* 重复起始信号（Repeated Start）切为读方向 */
    si2c_start();
    if (si2c_write_byte((uint8_t)((dev_addr_7bit << 1U) | 0x01U)) != 0U) {
        si2c_stop();
        return 1U;
    }

    /* 连续读 len 字节：前 len-1 字节回 ACK，最后一字节回 NACK */
    for (i = 0U; i < len; i++) {
        buf[i] = si2c_read_byte((i + 1U < len) ? 1U : 0U);
    }

    si2c_stop();
    return 0U;
}
