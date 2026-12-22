#include "can_slave.h"

#include <stdio.h>
#include <string.h>
#include "stm32f10x.h"

#include "bsp_tick.h"
#include "can_protocol.h"
#include "doser_pump.h"

/*
 * [成员 A 负责] F103 CAN1 从站实现（PA11=RX, PA12=TX, APB1=36 MHz, 250 kbit/s）。
 */

/* 环形接收缓冲区大小（必须为 2 的幂，容纳突发 CAN 报文） */
#define CAN_SLAVE_RX_BUF_SIZE     16U
#define CAN_SLAVE_RX_BUF_MASK     (CAN_SLAVE_RX_BUF_SIZE - 1U)

/* 周期发送节拍（ms）：心跳 100 ms 对齐协议宏，状态 200 ms */
#define CAN_STATUS_PERIOD_MS      200U

/* 32 位过滤器掩码仅锁 bit2(IDE=0 标准帧) 和 bit1(RTR=0 数据帧) */
#define CAN_FILTER_STD_DATA_MASK  0x0006U

/* 中断->主循环 无锁单生产者单消费者环形缓冲 */
static CanRxMsg          s_rx_ring[CAN_SLAVE_RX_BUF_SIZE];
static volatile uint8_t  s_rx_head = 0U;
static volatile uint8_t  s_rx_tail = 0U;

static volatile uint32_t s_rx_isr_cnt    = 0U;
static volatile uint32_t s_rx_drop_cnt   = 0U;
static uint32_t          s_master_hb_cnt = 0U;

static bool              s_can_ready        = false;
static bool              s_master_online    = false;
static uint32_t          s_last_master_hb   = 0U;
static uint32_t          s_last_node_hb_tx  = 0U;
static uint32_t          s_last_status_tx   = 0U;
static uint8_t           s_node_hb_seq      = 0U;
static can_doser_state_t s_last_tx_state    = CAN_DOSER_IDLE;

/*
 * 初始化 PA11 (CAN_RX 上拉输入) 与 PA12 (CAN_TX 复用推挽输出)。
 */
static void can1_gpio_init(void)
{
    GPIO_InitTypeDef gpio_init;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);

    /* PA11 = CAN_RX：上拉输入使总线浮空时保持隐性高电平 */
    gpio_init.GPIO_Pin   = GPIO_Pin_11;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode  = GPIO_Mode_IPU;
    GPIO_Init(GPIOA, &gpio_init);

    /* PA12 = CAN_TX：复用推挽输出 */
    gpio_init.GPIO_Pin   = GPIO_Pin_12;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_Init(GPIOA, &gpio_init);
}

/*
 * 配置 CAN1 过滤器 0（32 位掩码模式 -> FIFO0），仅放行 11 位标准数据帧。
 */
static void can1_filter_init(void)
{
    CAN_FilterInitTypeDef filter;

    filter.CAN_FilterNumber         = 0U;
    filter.CAN_FilterMode           = CAN_FilterMode_IdMask;
    filter.CAN_FilterScale          = CAN_FilterScale_32bit;
    filter.CAN_FilterIdHigh         = 0x0000U;
    filter.CAN_FilterIdLow          = 0x0000U;
    filter.CAN_FilterMaskIdHigh     = 0x0000U;
    filter.CAN_FilterMaskIdLow      = CAN_FILTER_STD_DATA_MASK;
    filter.CAN_FilterFIFOAssignment = CAN_Filter_FIFO0;
    filter.CAN_FilterActivation     = ENABLE;
    CAN_FilterInit(&filter);
}

/*
 * 配置 CAN1 FIFO0 接收中断（USB_LP_CAN1_RX0_IRQn，仅在主循环外入队）。
 */
static void can1_nvic_init(void)
{
    NVIC_InitTypeDef nvic_init;

    nvic_init.NVIC_IRQChannel                   = USB_LP_CAN1_RX0_IRQn;
    nvic_init.NVIC_IRQChannelPreemptionPriority = 1U;
    nvic_init.NVIC_IRQChannelSubPriority        = 0U;
    nvic_init.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic_init);
}

/*
 * 非阻塞发送标准 CAN 数据帧：绝不死等 ACK，防止断线时阻塞蠕动泵计时与保护。
 */
static bool can1_send_std_frame(uint16_t std_id, const uint8_t *data, uint8_t dlc)
{
    CanTxMsg tx_msg;
    uint8_t  mailbox;

    if (!s_can_ready) {
        return false;
    }

    memset(&tx_msg, 0, sizeof(tx_msg));
    tx_msg.StdId = std_id;
    tx_msg.ExtId = 0U;
    tx_msg.IDE   = CAN_Id_Standard;
    tx_msg.RTR   = CAN_RTR_Data;
    tx_msg.DLC   = (dlc <= 8U) ? dlc : 8U;
    if ((tx_msg.DLC > 0U) && (data != NULL)) {
        memcpy(tx_msg.Data, data, tx_msg.DLC);
    }

    mailbox = CAN_Transmit(CAN1, &tx_msg);
    if (mailbox == CAN_TxStatus_NoMailBox) {
        /* 断线无人应答时旧帧可能占满 3 个邮箱，清空滞留邮箱后覆写发送最新状态 */
        CAN_CancelTransmit(CAN1, 0U);
        CAN_CancelTransmit(CAN1, 1U);
        CAN_CancelTransmit(CAN1, 2U);
        mailbox = CAN_Transmit(CAN1, &tx_msg);
    }
    return (mailbox != CAN_TxStatus_NoMailBox);
}

static void send_ack_frame(uint8_t seq, uint8_t err_code)
{
    uint8_t payload[8];

    memset(payload, 0, sizeof(payload));
    payload[0] = seq;
    payload[1] = err_code;
    (void)can1_send_std_frame(CAN_FRAME_ID_ACK(CAN_NODE_DOSER_F103), payload, 8U);
}

static void send_status_frame(const doser_status_t *st, uint32_t now_ms)
{
    uint8_t payload[8];

    memset(payload, 0, sizeof(payload));
    payload[0] = (uint8_t)st->state;
    payload[1] = st->progress_pct;
    payload[2] = (uint8_t)(st->dosed_tenth_ml & 0xFFU);
    payload[3] = (uint8_t)((st->dosed_tenth_ml >> 8) & 0xFFU);
    payload[4] = st->fault_code;

    (void)can1_send_std_frame(CAN_FRAME_ID_STATUS(CAN_NODE_DOSER_F103), payload, 8U);
    s_last_status_tx = now_ms;
    s_last_tx_state  = st->state;
}

static void send_node_hb_frame(const doser_status_t *st, uint32_t now_ms)
{
    uint8_t payload[8];

    memset(payload, 0, sizeof(payload));
    payload[0] = s_node_hb_seq++;
    payload[1] = (uint8_t)st->state;
    payload[2] = st->fault_code;

    (void)can1_send_std_frame(CAN_FRAME_ID_HB(CAN_NODE_DOSER_F103), payload, 8U);
    s_last_node_hb_tx = now_ms;
}

/*
 * 从无锁环形缓冲取出 1 帧收到的 CAN 报文。
 */
static bool can1_pop_rx_frame(CanRxMsg *out)
{
    uint8_t tail = s_rx_tail;

    if (tail == s_rx_head) {
        return false;
    }
    *out      = s_rx_ring[tail];
    s_rx_tail = (uint8_t)((tail + 1U) & CAN_SLAVE_RX_BUF_MASK);
    return true;
}

/*
 * CAN1 FIFO0 接收中断服务函数（对齐 startup_stm32f10x_md.s 向量名）。
 */
void USB_LP_CAN1_RX0_IRQHandler(void)
{
    CanRxMsg rx_msg;

    while (CAN_MessagePending(CAN1, CAN_FIFO0) > 0U) {
        uint8_t next_head;
        CAN_Receive(CAN1, CAN_FIFO0, &rx_msg);
        s_rx_isr_cnt++;

        next_head = (uint8_t)((s_rx_head + 1U) & CAN_SLAVE_RX_BUF_MASK);
        if (next_head != s_rx_tail) {
            s_rx_ring[s_rx_head] = rx_msg;
            s_rx_head            = next_head;
        } else {
            s_rx_drop_cnt++;
        }
    }

    if (CAN_GetFlagStatus(CAN1, CAN_FLAG_FOV0) != RESET) {
        CAN_ClearFlag(CAN1, CAN_FLAG_FOV0);
    }
}

/*
 * 初始化 F103 CAN1 从站（APB1=36 MHz，36M / (9 * (1 + 13 + 2)) = 250 kbit/s，采样点 87.5%）。
 */
void can_slave_init(void)
{
    CAN_InitTypeDef can_init;
    uint8_t         init_ret;

    s_can_ready      = false;
    s_master_online  = false;
    s_rx_head        = 0U;
    s_rx_tail        = 0U;
    s_rx_isr_cnt     = 0U;
    s_rx_drop_cnt    = 0U;
    s_master_hb_cnt  = 0U;
    s_node_hb_seq    = 0U;
    s_last_tx_state  = CAN_DOSER_IDLE;

    can1_gpio_init();
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_CAN1, ENABLE);

    CAN_DeInit(CAN1);
    CAN_StructInit(&can_init);

    can_init.CAN_TTCM      = DISABLE;
    can_init.CAN_ABOM      = ENABLE;          /* Bus-Off 后自动恢复 */
    can_init.CAN_AWUM      = DISABLE;
    can_init.CAN_NART      = DISABLE;         /* 允许自动重传 */
    can_init.CAN_RFLM      = DISABLE;
    can_init.CAN_TXFP      = ENABLE;
    can_init.CAN_Mode      = CAN_Mode_Normal; /* M5 双机正常总线模式 */
    can_init.CAN_SJW       = CAN_SJW_1tq;
    can_init.CAN_BS1       = CAN_BS1_13tq;
    can_init.CAN_BS2       = CAN_BS2_2tq;
    can_init.CAN_Prescaler = 9U;

    init_ret = CAN_Init(CAN1, &can_init);
    if (init_ret != CAN_InitStatus_Success) {
        printf("[CAN1 M5] 错误: CAN1 初始化失败 (请检查 PA11 上拉或 SN65HVD230 3.3V 供电)\r\n");
        return;
    }

    can1_filter_init();
    CAN_ITConfig(CAN1, CAN_IT_FMP0, ENABLE);
    can1_nvic_init();

    s_last_master_hb  = bsp_millis();
    s_last_node_hb_tx = s_last_master_hb;
    s_last_status_tx  = s_last_master_hb;
    s_can_ready       = true;

    printf("[CAN1 M5] 从站就绪 (节点=0x%02X, 250 kbps, PA11=RX / PA12=TX, 模式=NORMAL)\r\n",
           (unsigned int)CAN_NODE_DOSER_F103);
}

/*
 * 处理单帧主控指令，实现 0x080 急停、0x100 主站心跳与 0x201 定量投加启停。
 */
static void handle_rx_frame(const CanRxMsg *rx, uint32_t now_ms)
{
    doser_status_t st;

    if ((rx->IDE != CAN_Id_Standard) || (rx->RTR != CAN_RTR_Data)) {
        return;
    }

    if (rx->StdId == CAN_ID_ESTOP) {
        doser_stop_emergency(DOSER_ERR_ESTOP);
        doser_get_status(&st);
        send_status_frame(&st, now_ms);
        printf("[CAN1 M5] 收到 0x080 全网急停帧！已立即切断 PA0 PWM\r\n");
        return;
    }

    if (rx->StdId == CAN_ID_MASTER_HB) {
        uint8_t hb_seq = (rx->DLC >= 1U) ? rx->Data[0] : 0U;
        s_last_master_hb = now_ms;
        s_master_hb_cnt++;
        if (!s_master_online) {
            s_master_online = true;
            printf("[CAN1 M5] F407 主站上线！(收到 0x100 心跳 seq=%u)\r\n",
                   (unsigned int)hb_seq);
        }
        return;
    }

    if (rx->StdId == CAN_FRAME_ID_CMD(CAN_NODE_DOSER_F103)) {
        uint8_t  cmd;
        uint8_t  seq;
        uint16_t vol_tenth_ml;
        uint8_t  err;

        if (rx->DLC < 4U) {
            send_ack_frame(0U, DOSER_ERR_INVALID_ARG);
            return;
        }

        cmd          = rx->Data[0];
        seq          = rx->Data[1];
        vol_tenth_ml = (uint16_t)rx->Data[2] | ((uint16_t)rx->Data[3] << 8);

        if (cmd == (uint8_t)CAN_CMD_DOSE_START) {
            err = doser_start_tenth_ml(vol_tenth_ml);
            printf("[CAN1 M5] 收到 0x201 启动投加: seq=%u 目标=%.1f mL -> ACK=%u\r\n",
                   (unsigned int)seq, (double)vol_tenth_ml * 0.1, (unsigned int)err);
        } else if (cmd == (uint8_t)CAN_CMD_DOSE_STOP) {
            doser_stop_normal();
            err = DOSER_ERR_NONE;
            printf("[CAN1 M5] 收到 0x201 正常停止投加: seq=%u -> ACK=0\r\n",
                   (unsigned int)seq);
        } else {
            err = DOSER_ERR_INVALID_ARG;
            printf("[CAN1 M5] 收到未知 0x201 命令=%u, seq=%u -> 拒绝\r\n",
                   (unsigned int)cmd, (unsigned int)seq);
        }

        send_ack_frame(seq, err);
        doser_get_status(&st);
        send_status_frame(&st, now_ms);
    }
}

/*
 * CAN1 从站非阻塞轮询：收帧分发 -> 500 ms 断线看门狗 -> 100 ms 心跳 -> 200 ms 状态帧。
 */
void can_slave_poll(void)
{
    uint32_t       now_ms = bsp_millis();
    CanRxMsg       rx_msg;
    doser_status_t st;

    if (!s_can_ready) {
        return;
    }

    /* 1. 排空环形缓冲中的全部 CAN 报文 */
    while (can1_pop_rx_frame(&rx_msg)) {
        handle_rx_frame(&rx_msg, now_ms);
    }

    /* 2. 主控 0x100 心跳超时检测（>500 ms 判定离线；若正在投加则毫秒级急停停泵） */
    if (s_master_online &&
        ((uint32_t)(now_ms - s_last_master_hb) > CAN_HEARTBEAT_TIMEOUT_MS)) {
        s_master_online = false;
        printf("[CAN1 M5] 警告: 主控 0x100 心跳超时 (>%u ms)，F407 已离线！\r\n",
               (unsigned int)CAN_HEARTBEAT_TIMEOUT_MS);

        doser_get_status(&st);
        if (st.state == CAN_DOSER_RUNNING) {
            doser_stop_emergency(DOSER_ERR_HEARTBEAT_TIMEOUT);
            doser_get_status(&st);
            send_status_frame(&st, now_ms);
            printf("[CAN1 M5] 断线急停保护生效！已立即切断 PA0 PWM 停泵 (故障码=%u)\r\n",
                   (unsigned int)st.fault_code);
        }
    }

    doser_get_status(&st);

    /* 3. 状态发生跳变（如投加完成 DONE / 急停 FAULT）时立即主动上报 0x301 */
    if ((st.state != s_last_tx_state) ||
        ((uint32_t)(now_ms - s_last_status_tx) >= CAN_STATUS_PERIOD_MS)) {
        send_status_frame(&st, now_ms);
    }

    /* 4. 每 100 ms 发送节点心跳 0x701 */
    if ((uint32_t)(now_ms - s_last_node_hb_tx) >= CAN_HEARTBEAT_PERIOD_MS) {
        send_node_hb_frame(&st, now_ms);
    }
}

bool can_slave_is_master_online(void)
{
    return s_master_online;
}

uint32_t can_slave_get_rx_count(void)
{
    return s_rx_isr_cnt;
}

uint32_t can_slave_get_hb_rx_count(void)
{
    return s_master_hb_cnt;
}

uint8_t can_slave_get_tec(void)
{
    return CAN_GetLSBTransmitErrorCounter(CAN1);
}

uint8_t can_slave_get_rec(void)
{
    return CAN_GetReceiveErrorCounter(CAN1);
}
