#ifndef CONTROL_TASK_H
#define CONTROL_TASK_H

#include "sys_event_if.h"

/*
 * [成员 C 负责] 核心控制任务：消费传感队列与命令队列驱动状态机，并发布互斥锁保护的状态快照。
 */
void control_task_init(void);

#endif /* CONTROL_TASK_H */
