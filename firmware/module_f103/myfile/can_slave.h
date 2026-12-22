#ifndef CAN_SLAVE_H
#define CAN_SLAVE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * [成员 A 负责] F103 CAN1 从站驱动（PA11 RX / PA12 TX -> SN65HVD230，250 kbit/s，节点 ID 0x01）。
 * 对齐 common/can_protocol.h 契约：
 *   - 接收：0x080 急停、0x100 主控心跳（>500 ms 超时自动急停）、0x201 定量投加启停命令；
 *   - 发送：0x281 ACK、0x301 蠕动泵状态周期帧（200 ms + 状态变化立即帧）、0x701 节点心跳（100 ms）。
 */

/* 初始化 PA11/PA12、CAN1 (250 kbps Normal 模式)、过滤器 0 与 RX0 接收中断 */
void can_slave_init(void);

/* 非阻塞主循环轮询：处理收帧命令、500 ms 主站心跳超时保护、发送 0x701/0x301 */
void can_slave_poll(void);

/* 查询当前是否与 F407 主站保持心跳在线 */
bool can_slave_is_master_online(void);

/* 诊断计数器：累计 CAN 收帧数、累计收到 0x100 主站心跳数、硬件错误计数 */
uint32_t can_slave_get_rx_count(void);
uint32_t can_slave_get_hb_rx_count(void);
uint8_t  can_slave_get_tec(void);
uint8_t  can_slave_get_rec(void);

#endif /* CAN_SLAVE_H */
