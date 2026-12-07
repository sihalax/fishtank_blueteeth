#include "control_task.h"

#include "cli_task.h"
#include "diag_task.h"
#include "motor_can_if.h"
#include "param_store.h"
#include "sensor_tasks.h"
#include "sensors_act_if.h"
#include "ui_lcd_task.h"

/*
 * [成员 C 负责] 核心控制任务与系统应用总入口默认桩实现，待阶段 3 补全队列、状态快照与手动看门狗联动。
 */
void control_task_init(void)
{
}

app_err_t sys_post_async_event(sys_async_event_t event)
{
    (void)event;
    return APP_OK;
}

void sys_ui_start(void)
{
    param_store_init();
    sensors_act_init();
    motor_can_init();
    control_task_init();
    sensor_tasks_init(NULL);
    diag_task_init();
    cli_task_init();
    ui_lcd_task_init();
}
