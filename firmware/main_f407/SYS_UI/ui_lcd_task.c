#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_lcd_task.h"

#include "control_task.h"
#include "motor_can_if.h"

/*
 * [成员 C 负责] NT35510 LCD 状态看板显示任务（只读，行缓存脏比对局部刷新）。
 * 第 1 步：创建任务骨架（空循环 + 心跳）。
 * 第 6 步：接入快照读取、8 行看板排版与脏比对局部刷新。
 *
 * 合流点亮步骤：
 *   1. 将野火 bsp_nt35510_lcd.c/.h、fonts.c/.h 拷入 BSP/（去掉 SPI Flash 中文字库依赖），
 *      并在 Keil 工程加入上述文件与 FWLIB/Src/stm32f4xx_fsmc.c；
 *   2. 将下方 LCD_HW_ENABLE 改为 1。
 */
#define LCD_HW_ENABLE   0

#if LCD_HW_ENABLE
#include "bsp_nt35510_lcd.h"
#endif

/* RGB565 颜色定义（与野火 bsp_nt35510_lcd.h 保持一致） */
#define LCD_COLOR_BLACK   0x0000U
#define LCD_COLOR_WHITE   0xFFFFU
#define LCD_COLOR_GREY    0xF7DEU
#define LCD_COLOR_RED     0xF800U
#define LCD_COLOR_GREEN   0x07E0U
#define LCD_COLOR_YELLOW  0xFFE0U
#define LCD_COLOR_CYAN    0x7FFFU

/* 480x800 竖屏 + Font16x32 版面参数（左右边距 16px → 每行 28 字符） */
#define LCD_LINE_COUNT    8U     /* 动态数据行数（行 0 ~ 行 7） */
#define LCD_LINE_CHARS    28U    /* 每行固定显示字符数（定宽补空格防残影） */
#define LCD_LINE_BUF      29U    /* 28 字符 + '\0' */
#define LCD_X_MARGIN      16U    /* 左/右边距（像素） */
#define LCD_TITLE_Y       24U    /* 标题栏 Y 坐标 */
#define LCD_SEP_Y         68U    /* 分割线 Y 坐标 */
#define LCD_DATA_Y0       96U    /* 第 0 行数据起始 Y 坐标 */
#define LCD_ROW_PITCH     48U    /* 行距（32px 字高 + 16px 间距） */
#define LCD_PERIOD_MS     300U   /* 刷新周期：300ms */

/* 行缓存（放静态区不占任务栈；开机全为 ""，首帧自动全画） */
static char     s_last_text[LCD_LINE_COUNT][LCD_LINE_BUF];
static uint16_t s_last_color[LCD_LINE_COUNT];

/* ==================== 底层硬件适配薄层 ==================== */

/* 初始化 NT35510 并清黑屏，画出只刷新一次的静态标题与分割线 */
static void lcd_hw_init_and_frame(void)
{
#if LCD_HW_ENABLE
    NT35510_Init();
    NT35510_GramScan(6);                          /* 480x800 竖屏 */
    LCD_SetFont(&Font16x32);                      /* 16x32 英文字体 */
    LCD_SetColors(LCD_COLOR_WHITE, LCD_COLOR_BLACK);
    NT35510_Clear(0, 0, LCD_X_LENGTH, LCD_Y_LENGTH);

    /* 静态标题栏与分割线（开机只画一次） */
    LCD_SetColors(LCD_COLOR_CYAN, LCD_COLOR_BLACK);
    NT35510_DispString_EN(LCD_X_MARGIN, LCD_TITLE_Y, "=== SMART FISH TANK ===");

    LCD_SetColors(LCD_COLOR_GREY, LCD_COLOR_BLACK);
    NT35510_DrawLine(LCD_X_MARGIN, LCD_SEP_Y,
                     (uint16_t)(LCD_X_LENGTH - LCD_X_MARGIN), LCD_SEP_Y);
#endif
}

/* 在指定动态行绘制定宽文本（黑底实心覆盖，无需先清行，零闪烁） */
static void lcd_hw_draw_line(uint8_t row, char *text, uint16_t fg_color)
{
#if LCD_HW_ENABLE
    uint16_t y = (uint16_t)(LCD_DATA_Y0 + (uint16_t)row * LCD_ROW_PITCH);
    LCD_SetColors(fg_color, LCD_COLOR_BLACK);
    NT35510_DispString_EN(LCD_X_MARGIN, y, text);
#else
    (void)row;
    (void)text;
    (void)fg_color;
#endif
}

/* ==================== 脏比对与内容格式化 ==================== */

/* 将 raw 补空格对齐为 28 字符，若内容或颜色相对上次变化则重画该行 */
static void draw_line_if_dirty(uint8_t row, const char *raw, uint16_t color)
{
    char padded[LCD_LINE_BUF];

    if (row >= LCD_LINE_COUNT) {
        return;
    }

    /* 左对齐并右侧补空格凑满 28 字符，超过则截断，保证盖掉旧字残影 */
    //“Temp : 25.6C”  ------->  “Temp : 25.6C                ”补上右侧空格变成28个字符
    (void)snprintf(padded, sizeof(padded), "%-28.28s", raw);

    if (strcmp(s_last_text[row], padded) == 0 && s_last_color[row] == color) {
        return; /* 文本与颜色均未变，跳过刷新 */
    }

    /* 更新缓存后再传给底层绘制（野火接口参数为 char *，直接传缓存数组安全无告警） */
    memcpy(s_last_text[row], padded, LCD_LINE_BUF);
    s_last_color[row] = color;
    lcd_hw_draw_line(row, s_last_text[row], color);
}

/* 根据状态机当前状态选择显示颜色 */
static uint16_t state_to_color(system_state_t state)
{
    switch (state) {
        case SYSTEM_STATE_ERROR:
            return LCD_COLOR_RED;
        case SYSTEM_STATE_MANUAL:
        case SYSTEM_STATE_MAINTENANCE:
            return LCD_COLOR_YELLOW;
        case SYSTEM_STATE_WATER_CHANGE:
        case SYSTEM_STATE_FEEDING:
            return LCD_COLOR_CYAN;
        default:
            return LCD_COLOR_GREEN;
    }
}

/* 拼接告警码字符串，返回 true 表示存在任意告警（用于染红） */
static bool build_alarm_text(const status_snapshot_t *s, char *out, size_t out_size)
{
    size_t pos = 0U;
    bool   has_alarm = false;

    out[0] = '\0';
    if (s->leak || s->leak_latched) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "LEAK ");
        has_alarm = true;
    }
    if (s->float_low && pos < out_size) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "LOW ");
        has_alarm = true;
    }
    if (s->pump_dry_run && pos < out_size) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "DRY ");
        has_alarm = true;
    }
    if (s->operation_timed_out && pos < out_size) {
        (void)snprintf(out + pos, out_size - pos, "TOUT");
        has_alarm = true;
    }
    if (!has_alarm) {
        (void)snprintf(out, out_size, "NONE");
    }
    return has_alarm;
}

/* 刷新一帧看板：读快照 + 成员 A 只读数据 → 逐行脏比对刷新 */
static void refresh_dashboard(void)
{
    status_snapshot_t s;
    char  raw[36];
    char  alarm_buf[24];
    float flow_lpm;
    bool  can_online;
    bool  has_alarm;

    if (control_task_get_snapshot(&s) != APP_OK) {
        return; /* 偶发拿锁超时，本拍跳过，下个 300ms 再刷 */
    }

    flow_lpm   = circ_pump_get_flow_lpm();
    can_online = can_master_is_module_online();

    /* 行 0：系统状态 */
    (void)snprintf(raw, sizeof(raw), "STATE : %s",
                   state_machine_state_to_string(s.state));
    draw_line_if_dirty(0U, raw, state_to_color(s.state));

    /* 行 1：水温 */
    (void)snprintf(raw, sizeof(raw), "TEMP  : %5.1f C", (double)s.temperature_c);
    draw_line_if_dirty(1U, raw, LCD_COLOR_WHITE);

    /* 行 2：液位距离 */
    (void)snprintf(raw, sizeof(raw), "LEVEL : %5.1f cm", (double)s.level_cm);
    draw_line_if_dirty(2U, raw, LCD_COLOR_WHITE);

    /* 行 3：TDS 水质（超过当前生效的换水阈值标黄提醒） */
    (void)snprintf(raw, sizeof(raw), "TDS   : %5.0f ppm", (double)s.tds_ppm);
    draw_line_if_dirty(3U, raw, (s.tds_ppm > s.tds_high_ppm) ? LCD_COLOR_YELLOW : LCD_COLOR_WHITE);

    /* 行 4：循环泵实时流速 */
    (void)snprintf(raw, sizeof(raw), "FLOW  : %5.2f L/m", (double)flow_lpm);
    draw_line_if_dirty(4U, raw, LCD_COLOR_WHITE);

    /* 行 5：开关执行器状态（进水/排水/加热） */
    (void)snprintf(raw, sizeof(raw), "ACT   : F:%d D:%d H:%d",
                   (int)s.fill_enabled, (int)s.drain_enabled, (int)s.heater_enabled);
    draw_line_if_dirty(5U, raw, LCD_COLOR_WHITE);

    /* 行 6：CAN 扩展节点在线状态 */
    (void)snprintf(raw, sizeof(raw), "CAN   : %s", can_online ? "ONLINE" : "OFFLINE");
    draw_line_if_dirty(6U, raw, can_online ? LCD_COLOR_GREEN : LCD_COLOR_RED);

    /* 行 7：告警码汇总 */
    has_alarm = build_alarm_text(&s, alarm_buf, sizeof(alarm_buf));
    (void)snprintf(raw, sizeof(raw), "ALARM : %s", alarm_buf);
    draw_line_if_dirty(7U, raw, has_alarm ? LCD_COLOR_RED : LCD_COLOR_GREEN);
}

/* ==================== FreeRTOS 显示任务 ==================== */

static void ui_lcd_task(void *pvParameters)
{
    (void)pvParameters;

    /* 清空行缓存，保证首帧 8 行全部绘制 */
    memset(s_last_text, 0, sizeof(s_last_text));
    memset(s_last_color, 0, sizeof(s_last_color));

    lcd_hw_init_and_frame();
    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        refresh_dashboard();
        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_LCD);
        //精确延时300ms，保证周期性刷新
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(LCD_PERIOD_MS));
    }
}

void ui_lcd_task_init(void)
{
    BaseType_t ret = xTaskCreate(ui_lcd_task, "lcd",
                                 LCD_TASK_STACK, NULL, LCD_TASK_PRIO,
                                 &xLcdTaskHandle);
    if (ret != pdPASS) {
        printf("[FATAL] create ui_lcd_task failed\r\n");
    }
}
