#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ui_lcd_task.h"

#include "control_task.h"
#include "motor_can_if.h"
#include "ui_cn_font.h"

/*
 * [成员 C 负责] NT35510 LCD 中文状态看板显示任务（只读，行缓存脏比对局部刷新）。
 * 布局（480x800 竖屏，内嵌 53 字 32x32 黑体小字库，零 W25Q128 依赖）：
 *   - 顶部居中青色标题 + 正下方居中 RTC 实时时钟（每秒脏比对刷新）+ 灰色分割线；
 *   - 下方 8 行中文动态数据（按屏幕列宽补空格凑满 28 列，零残影、零闪烁）。
 */
#define LCD_HW_ENABLE   1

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

/* 480x800 竖屏版面参数（英文 16x32 占 1 列，中文 32x32 占 2 列，每行 28 列 = 448px） */
#define LCD_LINE_COUNT    8U     /* 动态数据行数（行 0 ~ 行 7） */
#define LCD_LINE_COLS     28U    /* 每行固定显示列数（防残影） */
#define LCD_LINE_BUF      64U    /* UTF-8 行缓冲区字节数（足装 14 汉字 + 空格 + '\0'） */
#define LCD_X_MARGIN      16U    /* 左/右边距（像素） */
#define LCD_TITLE_X       48U    /* 标题居中 X：(480 - (8*16 + 8*32)) / 2 = 48 */
#define LCD_TITLE_Y       20U    /* 标题栏 Y 坐标 */
#define LCD_TIME_X        176U   /* 时间居中 X：(480 - 8*16) / 2 = 176 */
#define LCD_TIME_Y        64U    /* RTC 时间 Y 坐标（紧贴标题正下方） */
#define LCD_SEP_Y         108U   /* 分割线 Y 坐标 */
#define LCD_DATA_Y0       132U   /* 第 0 行数据起始 Y 坐标 */
#define LCD_ROW_PITCH     52U    /* 行距（32px 字高 + 20px 间距） */
#define LCD_PERIOD_MS     300U   /* 刷新周期：300ms */

/* 行缓存与时间缓存（放静态区不占任务栈；开机全为 ""，首帧自动全画） */
static char     s_last_time[16];
static char     s_last_text[LCD_LINE_COUNT][LCD_LINE_BUF];
static uint16_t s_last_color[LCD_LINE_COUNT];

/* ==================== 底层 UTF-8 中英文混排绘制 ==================== */

#if LCD_HW_ENABLE
/* 按 UTF-8 3 字节查找 32x32 黑体点阵，未命中返回 NULL */
static const uint8_t *find_cn_glyph(const uint8_t *utf8)
{
    size_t i;
    for (i = 0U; i < UI_CN_FONT_COUNT; i++) {
        if (g_ui_cn_font[i].utf8[0] == utf8[0] &&
            g_ui_cn_font[i].utf8[1] == utf8[1] &&
            g_ui_cn_font[i].utf8[2] == utf8[2]) {
            return g_ui_cn_font[i].data;
        }
    }
    return NULL;
}

/* 通过 FSMC 窗口高速绘制单个 32x32 汉字（高位在前，黑底覆盖零闪烁） */
static void lcd_hw_draw_cn_char(uint16_t x, uint16_t y,
                                const uint8_t *glyph, uint16_t fg_color)
{
    uint16_t row;
    uint8_t  col_byte;
    uint8_t  bit;

    NT35510_OpenWindow(x, y, 32U, 32U);
    *(__IO uint16_t *)(FSMC_Addr_NT35510_CMD) = CMD_SetPixel;

    for (row = 0U; row < 32U; row++) {
        for (col_byte = 0U; col_byte < 4U; col_byte++) {
            uint8_t b = (glyph != NULL) ? glyph[row * 4U + col_byte] : 0U;
            for (bit = 0U; bit < 8U; bit++) {
                uint16_t px = ((b & (uint8_t)(0x80U >> bit)) != 0U)
                                  ? fg_color
                                  : LCD_COLOR_BLACK;
                *(__IO uint16_t *)(FSMC_Addr_NT35510_DATA) = px;
            }
        }
    }
}

/* 在 (x, y) 处绘制 UTF-8 中英文混排字符串（英文 16x32，汉字 32x32） */
static void lcd_hw_draw_utf8_str(uint16_t x, uint16_t y,
                                 const char *text, uint16_t fg_color)
{
    const uint8_t *p = (const uint8_t *)text;

    LCD_SetColors(fg_color, LCD_COLOR_BLACK);

    while (*p != '\0') {
        if (*p < 0x80U) {
            NT35510_DispChar_EN(x, y, (char)(*p));
            x = (uint16_t)(x + 16U);
            p += 1U;
        } else if (((*p & 0xF0U) == 0xE0U) && (p[1] != '\0') && (p[2] != '\0')) {
            lcd_hw_draw_cn_char(x, y, find_cn_glyph(p), fg_color);
            x = (uint16_t)(x + 32U);
            p += 3U;
        } else {
            p += 1U;
        }
    }
}
#endif

/* 初始化 NT35510 并清黑屏，画出只刷新一次的居中标题与分割线 */
static void lcd_hw_init_and_frame(void)
{
#if LCD_HW_ENABLE
    NT35510_Init();
    NT35510_GramScan(6);                          /* 480x800 竖屏 */
    LCD_SetFont(&Font16x32);                      /* 16x32 英文字体 */
    LCD_SetColors(LCD_COLOR_WHITE, LCD_COLOR_BLACK);
    NT35510_Clear(0, 0, LCD_X_LENGTH, LCD_Y_LENGTH);

    /* 静态居中标题栏与分割线（开机只画一次） */
    lcd_hw_draw_utf8_str(LCD_TITLE_X, LCD_TITLE_Y,
                         "=== 智能鱼缸控制系统 ===", LCD_COLOR_CYAN);

    LCD_SetColors(LCD_COLOR_GREY, LCD_COLOR_BLACK);
    NT35510_DrawLine(LCD_X_MARGIN, LCD_SEP_Y,
                     (uint16_t)(LCD_X_LENGTH - LCD_X_MARGIN), LCD_SEP_Y);
#endif
}

static void lcd_hw_draw_time(const char *time_str)
{
#if LCD_HW_ENABLE
    lcd_hw_draw_utf8_str(LCD_TIME_X, LCD_TIME_Y, time_str, LCD_COLOR_WHITE);
#else
    (void)time_str;
#endif
}

static void lcd_hw_draw_line(uint8_t row, const char *text, uint16_t fg_color)
{
#if LCD_HW_ENABLE
    uint16_t y = (uint16_t)(LCD_DATA_Y0 + (uint16_t)row * LCD_ROW_PITCH);
    lcd_hw_draw_utf8_str(LCD_X_MARGIN, y, text, fg_color);
#else
    (void)row;
    (void)text;
    (void)fg_color;
#endif
}

/* ==================== 脏比对与内容格式化 ==================== */

/* 按显示列宽（ASCII=1 列，UTF-8 汉字=2 列）右侧补空格凑满 target_cols 列，防残影且绝不截断汉字 */
static void pad_utf8_line(const char *raw, char *out, size_t out_size, uint8_t target_cols)
{
    const uint8_t *p    = (const uint8_t *)raw;
    size_t         pos  = 0U;
    uint8_t        cols = 0U;

    while (*p != '\0' && cols < target_cols) {
        if (*p < 0x80U) {
            if (pos + 1U >= out_size) {
                break;
            }
            out[pos++] = (char)(*p);
            cols += 1U;
            p += 1U;
        } else if (((*p & 0xF0U) == 0xE0U) && (p[1] != '\0') && (p[2] != '\0')) {
            if ((cols + 2U > target_cols) || (pos + 3U >= out_size)) {
                break;
            }
            out[pos++] = (char)p[0];
            out[pos++] = (char)p[1];
            out[pos++] = (char)p[2];
            cols += 2U;
            p += 3U;
        } else {
            p += 1U;
        }
    }

    while (cols < target_cols && (pos + 1U) < out_size) {
        out[pos++] = ' ';
        cols += 1U;
    }
    out[pos] = '\0';
}

/* 若时间文本相对上次变化，重画标题下方居中的 RTC 时钟 */
static void draw_time_if_dirty(uint8_t h, uint8_t m, uint8_t s)
{
    char cur[16];
    (void)snprintf(cur, sizeof(cur), "%02u:%02u:%02u",
                   (unsigned int)h, (unsigned int)m, (unsigned int)s);
    if (strcmp(s_last_time, cur) == 0) {
        return;
    }
    memcpy(s_last_time, cur, sizeof(s_last_time));
    lcd_hw_draw_time(s_last_time);
}

/* 将 raw 按 28 列补空格，若文本或颜色变化则局部重画该行 */
static void draw_line_if_dirty(uint8_t row, const char *raw, uint16_t color)
{
    char padded[LCD_LINE_BUF];

    if (row >= LCD_LINE_COUNT) {
        return;
    }

    pad_utf8_line(raw, padded, sizeof(padded), LCD_LINE_COLS);

    if (strcmp(s_last_text[row], padded) == 0 && s_last_color[row] == color) {
        return; /* 文本与颜色均未变，跳过刷新 */
    }

    memcpy(s_last_text[row], padded, LCD_LINE_BUF);
    s_last_color[row] = color;
    lcd_hw_draw_line(row, s_last_text[row], color);
}

static const char *state_to_cn_string(system_state_t state)
{
    switch (state) {
        case SYSTEM_STATE_IDLE:         return "待机";
        case SYSTEM_STATE_FILLING:      return "补水";
        case SYSTEM_STATE_DRAINING:     return "排水";
        case SYSTEM_STATE_HEATING:      return "加热";
        case SYSTEM_STATE_WATER_CHANGE: return "换水";
        case SYSTEM_STATE_FEEDING:      return "喂食";
        case SYSTEM_STATE_MAINTENANCE:  return "维护";
        case SYSTEM_STATE_MANUAL:       return "手动";
        case SYSTEM_STATE_ERROR:        return "故障";
        default:                        return "未知";
    }
}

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

/* 拼接中文告警码字符串，返回 true 表示存在任意告警（用于染红） */
static bool build_alarm_text(const status_snapshot_t *s, char *out, size_t out_size)
{
    size_t pos       = 0U;
    bool   has_alarm = false;

    out[0] = '\0';
    if (s->leak || s->leak_latched) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "漏水 ");
        has_alarm = true;
    }
    if (s->float_low && pos < out_size) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "低位 ");
        has_alarm = true;
    }
    if (s->pump_dry_run && pos < out_size) {
        pos += (size_t)snprintf(out + pos, out_size - pos, "干转 ");
        has_alarm = true;
    }
    if (s->operation_timed_out && pos < out_size) {
        (void)snprintf(out + pos, out_size - pos, "超时");
        has_alarm = true;
    }
    if (!has_alarm) {
        (void)snprintf(out, out_size, "正常");
    }
    return has_alarm;
}

/* 刷新一帧看板：读快照 + 成员 A 只读数据 → 居中时钟 + 8 行中文脏比对刷新 */
static void refresh_dashboard(void)
{
    status_snapshot_t s;
    char  raw[LCD_LINE_BUF];
    char  alarm_buf[48];
    float flow_lpm;
    bool  doser_ready;
    bool  has_alarm;

    if (control_task_get_snapshot(&s) != APP_OK) {
        return;
    }

    flow_lpm    = circ_pump_get_flow_lpm();
    doser_ready = can_master_is_module_online();

    /* 标题下方居中 RTC 实时时间 */
    draw_time_if_dirty(s.rtc_hour, s.rtc_min, s.rtc_sec);

    /* 行 0：系统状态 */
    (void)snprintf(raw, sizeof(raw), "状态: %s", state_to_cn_string(s.state));
    draw_line_if_dirty(0U, raw, state_to_color(s.state));

    /* 行 1：水温 */
    (void)snprintf(raw, sizeof(raw), "水温: %5.1f C", (double)s.temperature_c);
    draw_line_if_dirty(1U, raw, LCD_COLOR_WHITE);

    /* 行 2：液位距离 */
    (void)snprintf(raw, sizeof(raw), "液位: %5.1f cm", (double)s.level_cm);
    draw_line_if_dirty(2U, raw, LCD_COLOR_WHITE);

    /* 行 3：TDS 水质（超过当前生效的换水阈值标黄提醒） */
    (void)snprintf(raw, sizeof(raw), "水质: %5.0f ppm", (double)s.tds_ppm);
    draw_line_if_dirty(3U, raw, (s.tds_ppm > s.tds_high_ppm) ? LCD_COLOR_YELLOW : LCD_COLOR_WHITE);

    /* 行 4：循环泵实时流速 */
    (void)snprintf(raw, sizeof(raw), "流速: %5.2f L/m", (double)flow_lpm);
    draw_line_if_dirty(4U, raw, LCD_COLOR_WHITE);

    /* 行 5：开关执行器状态（进水/排水/加热） */
    (void)snprintf(raw, sizeof(raw), "执行: 进水%s 排水%s 加热%s",
                   s.fill_enabled ? "开" : "关",
                   s.drain_enabled ? "开" : "关",
                   s.heater_enabled ? "开" : "关");
    draw_line_if_dirty(5U, raw, LCD_COLOR_WHITE);

    /* 行 6：蠕动泵投加状态 + 最近下一次每日定时计划 */
    if (!doser_ready) {
        (void)snprintf(raw, sizeof(raw), "投加: 关闭");
    } else {
        uint8_t  enabled_cnt = 0U;
        uint8_t  next_idx    = 0U;
        uint16_t best_delta  = 0xFFFFU;
        uint16_t now_m       = (uint16_t)s.rtc_hour * 60U + (uint16_t)s.rtc_min;
        uint8_t  i;

        for (i = 0U; i < FEED_SCHED_SLOTS; i++) {
            if (s.sched[i].enabled != 0U) {
                enabled_cnt++;
                uint16_t slot_m = (uint16_t)s.sched[i].hour * 60U + (uint16_t)s.sched[i].min;
                uint16_t delta  = (slot_m >= now_m) ? (uint16_t)(slot_m - now_m)
                                                    : (uint16_t)(1440U - now_m + slot_m);
                
                if (delta < best_delta) {
                    best_delta = delta;
                    next_idx   = i;
                }
            }
        }

        if (enabled_cnt > 0U) {
            (void)snprintf(raw, sizeof(raw), "投加: 就绪 %02u:%02u %umL [%u]",
                           (unsigned int)s.sched[next_idx].hour,
                           (unsigned int)s.sched[next_idx].min,
                           (unsigned int)s.sched[next_idx].feed_ml,
                           (unsigned int)enabled_cnt);
        } else {
            (void)snprintf(raw, sizeof(raw), "投加: 就绪 定时关");
        }
    }
    draw_line_if_dirty(6U, raw, doser_ready ? LCD_COLOR_GREEN : LCD_COLOR_RED);

    /* 行 7：警告汇总 */
    has_alarm = build_alarm_text(&s, alarm_buf, sizeof(alarm_buf));
    (void)snprintf(raw, sizeof(raw), "警告: %s", alarm_buf);
    draw_line_if_dirty(7U, raw, has_alarm ? LCD_COLOR_RED : LCD_COLOR_GREEN);
}

/* ==================== FreeRTOS 显示任务 ==================== */

static void ui_lcd_task(void *pvParameters)
{
    TickType_t last_wake;
    (void)pvParameters;

    /* 清空缓存，保证首帧时间与 8 行数据全部绘制 */
    memset(s_last_time, 0, sizeof(s_last_time));
    memset(s_last_text, 0, sizeof(s_last_text));
    memset(s_last_color, 0, sizeof(s_last_color));

    lcd_hw_init_and_frame();
    last_wake = xTaskGetTickCount();

    for (;;) {
        refresh_dashboard();
        xEventGroupSetBits(xHeartbeatGroup, HEARTBEAT_LCD);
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
