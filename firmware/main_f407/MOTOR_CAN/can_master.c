#include <stdio.h>
#include <string.h>

#include "stm32f4xx.h"
#include "FreeRTOS.h"
#include "queue.h"

#include "can_master.h"
#include "can_protocol.h"
#include "pump_pid.h"

/* FreeRTOS 接收队列深度（帧数），大于硬件 FIFO0 的 3 帧深度以吸收突发报文 */
#define CAN_RX_QUEUE_LEN         8U
/* 等待硬件发送邮箱完成的最大轮询次数，防总线异常时死等 */
#define CAN_TX_WAIT_MAX_LOOPS    100000U
/* M1 回环自测等待接收队列超时时间（单位：ms） */
#define CAN_LOOPBACK_TIMEOUT_MS  100U
/* CAN2_RX0 抢占优先级：必须 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5) */
#define CAN_RX0_NVIC_PRIORITY    6U
/* STM32F407 双 CAN 共 28 组过滤器：0~13 归 CAN1，14~27 归 CAN2 */
#define CAN2_SLAVE_START_BANK    14U
#define CAN2_FILTER_NUM          14U
/* 32 位掩码仅锁 bit2(IDE=0 标准帧) 和 bit1(RTR=0 数据帧) */
#define CAN_FILTER_STD_DATA_MASK 0x0006U

/* M1 自测投加量：100 表示 10.0 mL（单位：0.1 mL） */
#define CAN_M1_TEST_VOLUME_TENTH 100U


/* CAN2 接收帧队列句柄（RX0 中断写入，任务读取） */
static QueueHandle_t s_can_rx_queue = NULL;

/* CAN2 队列与外设初始化完成标志 */
static bool s_can_ready = false;

/* 诊断统计：RX0 中断收帧总数、队列满丢帧总数、回环递增序号 */
static volatile uint32_t s_can_rx_isr_cnt = 0U;
static volatile uint32_t s_can_rx_drop_cnt = 0U;
static uint8_t s_loopback_seq = 0U;

static void can2_gpio_init(void)
{
    GPIO_InitTypeDef gpio;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource12, GPIO_AF_CAN2);
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource13, GPIO_AF_CAN2);

    gpio.GPIO_Pin = GPIO_Pin_12 | GPIO_Pin_13;
    gpio.GPIO_Mode = GPIO_Mode_AF;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_UP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &gpio);
}


/*
 * 配置 CAN2 专属过滤器 14（32 位掩码模式 -> FIFO0），仅放行 11 位标准数据帧。
 */
static void can2_filter_init(void)
{
    CAN_FilterInitTypeDef filter;

    CAN_SlaveStartBank(CAN2_SLAVE_START_BANK);

    filter.CAN_FilterNumber = CAN2_FILTER_NUM;
    filter.CAN_FilterMode = CAN_FilterMode_IdMask;
    filter.CAN_FilterScale = CAN_FilterScale_32bit;
    /* 期望值 FR1 = 0：IDE=0(标准帧)、RTR=0(数据帧) */
    filter.CAN_FilterIdHigh = 0x0000U;
    filter.CAN_FilterIdLow = 0x0000U;
    /* 掩码 FR2 = 0x00000006：只比对 bit2(IDE) 和 bit1(RTR)，其余位不关心 */
    filter.CAN_FilterMaskIdHigh = 0x0000U;
    filter.CAN_FilterMaskIdLow = CAN_FILTER_STD_DATA_MASK;
    filter.CAN_FilterFIFOAssignment = CAN_Filter_FIFO0;
    filter.CAN_FilterActivation = ENABLE;

    CAN_FilterInit(&filter);
}

/*
 * 配置 CAN2 FIFO0 接收中断的 NVIC 通道与优先级。
 */
static void can2_nvic_init(void)
{
    NVIC_InitTypeDef nvic;

    nvic.NVIC_IRQChannel = CAN2_RX0_IRQn;
    /* main.c 已配置 PriorityGroup_4，此处抢占优先级 6 >= 5，允许安全调用 FromISR */
    nvic.NVIC_IRQChannelPreemptionPriority = CAN_RX0_NVIC_PRIORITY;
    nvic.NVIC_IRQChannelSubPriority = 0U;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);
}

/*
 * 通过 CAN2 发送一帧标准数据帧。
 * 参数：std_id 标准帧 ID(0x000~0x7FF)；data 载荷首地址；dlc 字节数(0~8)。
 * 返回：APP_OK 成功；APP_ERR_INVALID_STATE 未就绪；APP_ERR_INVALID_ARG 参数越界；
 *       APP_ERR_TIMEOUT 无空邮箱或发送超时；APP_FAIL 硬件发送失败。
 */
static app_err_t can2_send_std_frame(uint16_t std_id, const uint8_t *data, uint8_t dlc)
{
    CanTxMsg tx_msg;
    uint8_t mailbox;
    uint8_t tx_status;
    uint32_t wait_loops = 0U;
    memset(&tx_msg, 0, sizeof(tx_msg));

    tx_msg.StdId = std_id;
    tx_msg.ExtId = 0;
    tx_msg.DLC = dlc;
    tx_msg.IDE = CAN_Id_Standard;
    tx_msg.RTR = CAN_RTR_Data;
    if(dlc > 0U)
    {
        memcpy(tx_msg.Data, data, dlc);
    }

    mailbox = CAN_Transmit(CAN2, &tx_msg);
    if(mailbox == CAN_TxStatus_NoMailBox)
    {
        return APP_ERR_NO_MEM;
    }
    do
    {
        tx_status = CAN_TransmitStatus(CAN2, mailbox);
        wait_loops ++;
        /* code */
    } while (tx_status == CAN_TxStatus_Pending && (wait_loops < CAN_TX_WAIT_MAX_LOOPS));

    if(tx_status == CAN_TxStatus_Ok)
    {
        return APP_OK;
    }

    if(tx_status == CAN_TxStatus_Failed)
    {
        return APP_FAIL;
    }

    if (tx_status == CAN_TxStatus_Pending) {
        CAN_CancelTransmit(CAN2, mailbox);
        return APP_ERR_TIMEOUT;
    }

    return APP_NONE;
}

/*
 * 初始化 CAN2 主站：建接收队列、开 CAN1|CAN2 时钟、配 250 kbit/s 位时序、
 * 过滤器 14 及 RX0 中断。
 */
void can_master_init(void)
{
    CAN_InitTypeDef can_init;
    uint8_t init_ret;

    s_can_ready = false;

    /* 1. 先创建队列再开中断，防止中断触发时队列句柄为空 */
    if(s_can_rx_queue == NULL)
    {
        s_can_rx_queue = xQueueCreate(CAN_RX_QUEUE_LEN, sizeof(CanRxMsg));
        if (s_can_rx_queue == NULL) 
        {
            printf("[CAN2] 错误: 队列创建失败\r\n");
            return;
        }
    }

    /* 2. 配置 PB12/PB13 复用 */
    can2_gpio_init();

    /* 3. 必须同时使能 CAN1 与 CAN2 时钟，否则 CAN2 滤波器配置写入无效 */
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_CAN1 | RCC_APB1Periph_CAN2, ENABLE);

    /* 4. 复位并初始化 CAN2：APB1=42 MHz，42M / (12 * (1 + 11 + 2)) = 250 kbit/s */
    CAN_DeInit(CAN2);
    CAN_StructInit(&can_init);

    can_init.CAN_TTCM = DISABLE;
    can_init.CAN_ABOM = ENABLE;         /* 总线 Bus-Off 后硬件自动恢复 */
    can_init.CAN_AWUM = DISABLE;
    can_init.CAN_NART = DISABLE;        /* 允许自动重传，保障报文可靠送达 */
    can_init.CAN_RFLM = DISABLE;        /* FIFO 满时不锁定，新帧覆盖旧帧防卡死 */
    can_init.CAN_TXFP = ENABLE;         /* 发送邮箱按提交先后顺序发送，保证命令有序 */
#if (CAN_MASTER_USE_LOOPBACK != 0U)
    can_init.CAN_Mode = CAN_Mode_LoopBack;
#else
    can_init.CAN_Mode = CAN_Mode_Normal;
#endif
    can_init.CAN_SJW = CAN_SJW_1tq;
    can_init.CAN_BS1 = CAN_BS1_11tq;
    can_init.CAN_BS2 = CAN_BS2_2tq;
    can_init.CAN_Prescaler = 12U;

    init_ret = CAN_Init(CAN2, &can_init);
    if (init_ret != CAN_InitStatus_Success) 
    {
        printf("[CAN2] 错误: can初始化失败(INAK timeout)\r\n");
        return;
    }

    /* 5. 配置过滤器 14 与 FIFO0 挂起中断 */
    can2_filter_init();
    CAN_ITConfig(CAN2, CAN_IT_FMP0, ENABLE);
    can2_nvic_init();

    s_can_ready = true;
#if (CAN_MASTER_USE_LOOPBACK != 0U)
    printf("[CAN2] 成功：初始化成功 (波特率250kbps, 模式=LOOPBACK)\r\n");
#else
    printf("[CAN2] 成功：初始化成功 (波特率250kbps, 模式=NORMAL)\r\n");
#endif
}

/*
 * CAN2 FIFO0 接收中断服务函数（覆盖 startup_stm32f40_41xxx.s 弱定义）。
 * 排空硬件 FIFO0 并投递到 FreeRTOS 队列，不在中断内打印串口。
 */
void CAN2_RX0_IRQHandler(void)
{
    CanRxMsg rx_msg;
    BaseType_t higher_prio_woken = pdFALSE;
    while (CAN_MessagePending(CAN2, CAN_FIFO0) > 0U)
    {
        CAN_Receive(CAN2, CAN_FIFO0, &rx_msg);
        s_can_rx_isr_cnt++;

        if (s_can_rx_queue != NULL)
        {
            if (xQueueSendFromISR(s_can_rx_queue, &rx_msg, &higher_prio_woken) != pdTRUE)
            {
                s_can_rx_drop_cnt++;
            }
        }
    }
    /* 若硬件 FIFO0 曾发生溢出，清除溢出标志 */
    if (CAN_GetFlagStatus(CAN2, CAN_FLAG_FOV0) != RESET) {
        CAN_ClearFlag(CAN2, CAN_FLAG_FOV0);
    }

    /* 若唤醒了更高优先级任务，退出中断后立刻切换上下文 */
    portYIELD_FROM_ISR(higher_prio_woken);

}

/*
 * M1 单板内部回环自测（必须在 FreeRTOS 任务上下文中调用）。
 * 发送 0x201 定量投加命令帧并从接收队列校验 ID、帧类型、长度及 8 字节载荷。
 * 返回：APP_OK 回环校验通过；其余错误码表示发送/超时/内容异常。
 */
app_err_t can_master_loopback_self_test(void)
{
    uint8_t tx_data[8];
    CanRxMsg rx_msg;
    uint16_t expected_id = CAN_FRAME_ID_CMD(CAN_NODE_DOSER_F103);
    app_err_t tx_err;

    if (!s_can_ready || s_can_rx_queue == NULL)
    {
        printf("[CAN2] 回环失败: 驱动未就绪\r\n");
        return APP_ERR_INVALID_STATE;
    }
    /* 发帧前先清空历史残留报文，确保收到的是本次回环帧 */
    (void)xQueueReset(s_can_rx_queue);

    /* 按 common/can_protocol.h 的 can_cmd_payload_t 小端字节序装填 8 字节 */
    s_loopback_seq++;
    memset(tx_data, 0, sizeof(tx_data));
    tx_data[0] = (uint8_t)CAN_CMD_DOSE_START;
    tx_data[1] = s_loopback_seq;
    tx_data[2] = (uint8_t)(CAN_M1_TEST_VOLUME_TENTH & 0xFFU);        /* 0x64 (100 低字节) */
    tx_data[3] = (uint8_t)((CAN_M1_TEST_VOLUME_TENTH >> 8) & 0xFFU); /* 0x00 (100 高字节) */

    tx_err = can2_send_std_frame(expected_id, tx_data, 8U);
    if (tx_err != APP_OK) {
        printf("[CAN2] 回环失败: 发送错误=%s, 错误码=0x%02X\r\n",
               app_err_to_str(tx_err), (unsigned int)CAN_GetLastErrorCode(CAN2));
        return tx_err;
    }

    if (xQueueReceive(s_can_rx_queue, &rx_msg, pdMS_TO_TICKS(CAN_LOOPBACK_TIMEOUT_MS)) != pdTRUE)
    {
        printf("[CAN2] 回环失败: 接收超时 (FIFO待读=%u, 中断次数=%u, 丢帧=%u, 错误码=0x%02X)\r\n",
               (unsigned int)CAN_MessagePending(CAN2, CAN_FIFO0),
               (unsigned int)s_can_rx_isr_cnt,
               (unsigned int)s_can_rx_drop_cnt,
               (unsigned int)CAN_GetLastErrorCode(CAN2));
        return APP_ERR_TIMEOUT;
    }

    /* 核对标准帧元数据及 8 字节载荷是否逐字节一致 */
    if ((rx_msg.StdId != expected_id) ||
        (rx_msg.IDE != CAN_Id_Standard) ||
        (rx_msg.RTR != CAN_RTR_Data) ||
        (rx_msg.DLC != 8U) ||
        (memcmp(tx_data, rx_msg.Data, 8U) != 0)) {
        printf("[CAN2] 回环失败: 数据不一致 收到ID=0x%03X 长度=%u 前4字节=%02X %02X %02X %02X\r\n",
               (unsigned int)rx_msg.StdId, (unsigned int)rx_msg.DLC,
               (unsigned int)rx_msg.Data[0], (unsigned int)rx_msg.Data[1],
               (unsigned int)rx_msg.Data[2], (unsigned int)rx_msg.Data[3]);
        return APP_ERR_INVALID_RESPONSE;
    }

    printf("[CAN2] 回环成功 序号=%u ID=0x%03X 长度=%u 数据=%02X %02X %02X %02X %02X %02X %02X %02X\r\n",
           (unsigned int)s_loopback_seq, (unsigned int)rx_msg.StdId, (unsigned int)rx_msg.DLC,
           (unsigned int)rx_msg.Data[0], (unsigned int)rx_msg.Data[1],
           (unsigned int)rx_msg.Data[2], (unsigned int)rx_msg.Data[3],
           (unsigned int)rx_msg.Data[4], (unsigned int)rx_msg.Data[5],
           (unsigned int)rx_msg.Data[6], (unsigned int)rx_msg.Data[7]);
    return APP_OK;
}


/*
 * 成员 A 电机与 CAN 子系统统一初始化入口（实现 motor_can_if.h）。
 */
void motor_can_init(void)
{
    pump_pid_init();
    can_master_init();
}

/* M5 阶段补全真实 CAN 命令下发与心跳监测，M1 保持契约可编译桩 */
app_err_t can_master_start_dosing(uint16_t volume_tenth_ml)
{
    (void)volume_tenth_ml;
    return APP_OK;
}

app_err_t can_master_stop_dosing(void)
{
    return APP_OK;
}

bool can_master_is_module_online(void)
{
    return false;
}
