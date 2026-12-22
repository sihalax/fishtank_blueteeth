#include <stdio.h>
#include "stm32f10x.h"

#include "bsp_tick.h"
#include "bsp_uart.h"
#include "can_slave.h"
#include "doser_pump.h"

/*
 * [成员 A 负责] M4/M5 F103 卡默尔直流蠕动泵定量投加与 CAN1 从站程序。
 * 说明：PC13 为蓝板自带心跳灯（低电平亮），全程非阻塞轮询，随时响应 's' 键或 CAN 断线急停。
 */

static void led_pc13_init(void)
{
    GPIO_InitTypeDef gpio_init;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);
    gpio_init.GPIO_Pin   = GPIO_Pin_13;
    gpio_init.GPIO_Speed = GPIO_Speed_2MHz;
    gpio_init.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_Init(GPIOC, &gpio_init);

    /* 默认熄灭（高电平灭） */
    GPIO_SetBits(GPIOC, GPIO_Pin_13);
}

static void led_pc13_toggle(void)
{
    if (GPIO_ReadOutputDataBit(GPIOC, GPIO_Pin_13) == Bit_SET) {
        GPIO_ResetBits(GPIOC, GPIO_Pin_13);
    } else {
        GPIO_SetBits(GPIOC, GPIO_Pin_13);
    }
}


static const char *doser_state_cn(can_doser_state_t st)
{
    switch (st) {
        case CAN_DOSER_RUNNING:
            return "运行中";
        case CAN_DOSER_DONE:
            return "已完成";
        case CAN_DOSER_FAULT:
            return "故障停机";
        case CAN_DOSER_IDLE:
        default:
            return "空闲";
    }
}


static void print_help_menu(void)
{
    printf("\r\n========================================\r\n");
    printf("[F103 M5] 卡默尔 12V 直流蠕动泵 CAN 从站就绪 (节点 0x%02X, 250 kbps)\r\n",
           (unsigned int)CAN_NODE_DOSER_F103);
    printf("当前主频: %lu Hz | 当前标定流速: %.1f mL/min | 死区补偿: %u ms\r\n",
           (unsigned long)SystemCoreClock,
           (double)DOSER_FLOW_TENTH_ML_PER_MIN * 0.1,
           (unsigned int)DOSER_DEADTIME_MS);
    printf("本地串口辅助指令（也可直接由 F407 通过 CAN 0x201 下发投加）:\r\n");
    printf("  p : 排空灌管 5.0 秒（标定前先把硅胶管吸满水）\r\n");
    printf("  c : 标定运行 15.0 秒（量筒测得 V mL，则把 DOSER_FLOW_TENTH_ML_PER_MIN 改为 V*40）\r\n");
    printf("  1 : 本地定量投加 5.0 mL\r\n");
    printf("  2 : 本地定量投加 10.0 mL\r\n");
    printf("  s : 紧急停止（立即关断 PA0 PWM）\r\n");
    printf("  ? : 查询蠕动泵与 CAN1 在线状态\r\n");
    printf("========================================\r\n");
}

static void print_status(const doser_status_t *st)
{
    printf("[蠕动泵] 状态=%s | 进度=%u%% | 已投=%.1f/%.1f mL | PWM=%u‰ | 故障码=%u | CAN主站=%s (收帧=%lu)\r\n",
           doser_state_cn(st->state),
           (unsigned int)st->progress_pct,
           (double)st->dosed_tenth_ml * 0.1,
           (double)st->target_tenth_ml * 0.1,
           (unsigned int)st->pwm_permille,
           (unsigned int)st->fault_code,
           can_slave_is_master_online() ? "在线" : "离线",
           (unsigned long)can_slave_get_rx_count());
}

int main(void)
{
    uint32_t          last_hb_ms   = 0U;
    uint32_t          last_rpt_ms  = 0U;
    can_doser_state_t prev_state   = CAN_DOSER_IDLE;

    /* 同步 72 MHz 系统主频并初始化 1 ms 滴答、LED、USART1 与 PA0 1 kHz PWM */
    SystemCoreClockUpdate();
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_2);
    bsp_tick_init();
    led_pc13_init();
    bsp_uart_init(115200U);
    doser_pump_init();
    can_slave_init();

    print_help_menu();

    for (;;) {
        uint32_t       now_ms = bsp_millis();
        int            ch;
        doser_status_t st;

        /* 1. 非阻塞推进蠕动泵软启、计时与到时瞬断 */
        doser_poll();

        /* 2. 非阻塞推进 CAN1 收帧、500 ms 主控心跳看门狗、0x701/0x301 上报 */
        can_slave_poll();

        /* 2. 处理串口单字符交互指令 */
        ch = bsp_uart_getc_nonblock();
        if (ch >= 0) {
            uint8_t err;
            if (ch == 'p' || ch == 'P') {
                err = doser_start_timed_ms(5000U);
                printf("[指令] 排空灌管 5.0 秒 -> %s\r\n", (err == 0U) ? "已启动" : "忙碌/拒绝");
            } else if (ch == 'c' || ch == 'C') {
                err = doser_start_timed_ms(15000U);
                printf("[指令] 15.0 秒标定运行 -> %s（结束后量取总出水 mL 乘以 40 填回标定宏）\r\n",
                       (err == 0U) ? "已启动" : "忙碌/拒绝");
            } else if (ch == '1') {
                err = doser_start_tenth_ml(50U);
                printf("[指令] 定量投加 5.0 mL -> %s\r\n", (err == 0U) ? "已启动" : "忙碌/拒绝");
            } else if (ch == '2') {
                err = doser_start_tenth_ml(100U);
                printf("[指令] 定量投加 10.0 mL -> %s\r\n", (err == 0U) ? "已启动" : "忙碌/拒绝");
            } else if (ch == 's' || ch == 'S') {
                doser_stop_emergency(DOSER_ERR_ESTOP);
                printf("[指令] 已执行紧急停止！\r\n");
            } else if (ch == '?') {
                doser_get_status(&st);
                print_status(&st);
                printf("[CAN1 诊断] 收帧=%lu | 收到主站心跳=%lu | 发送错误计数TEC=%u | 接收错误计数REC=%u\r\n",
                       (unsigned long)can_slave_get_rx_count(),
                       (unsigned long)can_slave_get_hb_rx_count(),
                       (unsigned int)can_slave_get_tec(),
                       (unsigned int)can_slave_get_rec());
            } else if (ch == 'h' || ch == 'H') {
                print_help_menu();
            }
        }

        /* 3. 状态边沿打印与运行中每 500 ms 进度播报 */
        doser_get_status(&st);
        if (st.state != prev_state) {
            print_status(&st);
            prev_state = st.state;
            last_rpt_ms = now_ms;
        } else if ((st.state == CAN_DOSER_RUNNING) &&
                   ((uint32_t)(now_ms - last_rpt_ms) >= 500U)) {
            print_status(&st);
            last_rpt_ms = now_ms;
        }

        /* 4. PC13 板载 LED 每 500 ms 翻转一次指示系统存活 */
        if ((uint32_t)(now_ms - last_hb_ms) >= 500U) {
            led_pc13_toggle();
            last_hb_ms = now_ms;
        }
    }
}

