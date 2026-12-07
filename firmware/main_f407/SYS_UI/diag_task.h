#ifndef DIAG_TASK_H
#define DIAG_TASK_H

/*
 * [成员 C 负责] 诊断任务：通过 FreeRTOS 事件组汇总各任务心跳喂 IWDG 看门狗并监控栈高水位。
 */
void diag_task_init(void);

#endif /* DIAG_TASK_H */
