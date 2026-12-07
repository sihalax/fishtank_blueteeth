#ifndef UI_LCD_TASK_H
#define UI_LCD_TASK_H

/*
 * [成员 C 负责] 板载 NT35510 液晶屏局部刷新显示任务（按行脏比对刷新，不阻塞控制任务）。
 */
void ui_lcd_task_init(void);

#endif /* UI_LCD_TASK_H */
