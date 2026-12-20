#ifndef SI2C_H
#define SI2C_H

#include <stdint.h>

/* 软件 I2C 半周期延时（微秒）：5us ≈ 100kHz 标准模式，改 2us ≈ 250kHz */
#define SI2C_DELAY_US   5U

/* 初始化 PB8(SCL) / PB9(SDA) 为开漏上拉输出并使能 DWT 微秒计数 */
void    si2c_init(void);

/* 底层 I2C 时序原语 */
void    si2c_start(void);
void    si2c_stop(void);
uint8_t si2c_write_byte(uint8_t data);    /* 返回 0=收到 ACK，1=NACK */
uint8_t si2c_read_byte(uint8_t send_ack); /* send_ack=1 回 ACK，0 回 NACK */

/* 通用 8 位内存/寄存器地址读写（返回 0=成功，1=无应答/参数错） */
uint8_t si2c_mem_write_byte(uint8_t dev_addr_7bit, uint8_t mem_addr, uint8_t data);
uint8_t si2c_mem_read_buf(uint8_t dev_addr_7bit, uint8_t mem_addr,
                          uint8_t *buf, uint16_t len);

#endif /* SI2C_H */
