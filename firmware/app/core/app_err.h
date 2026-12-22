#ifndef APP_ERR_H
#define APP_ERR_H

/*
 * 通用应用层错误码定义（参考 GustavoPellanda/IOT_Fish_Tank 改造，脱离平台 SDK）。
 */
typedef enum {
    APP_NONE = 0,             /* 无错误/未初始化占位 */
    APP_OK,                   /* 成功 */
    APP_FAIL,                 /* 通用失败（如队列满、执行器驱动报错、EEPROM 读写失败） */
    APP_ERR_INVALID_ARG,      /* 参数非法（如空指针、喂食量为 0、阈值越界） */
    APP_ERR_INVALID_STATE,    /* 当前状态不允许（如非手动控泵、ERROR 锁存期间发指令、节点离线喂食） */
    APP_ERR_NO_MEM,           /* 内存/堆空间不足 */
    APP_ERR_TIMEOUT,          /* 操作超时（如超声波无回波、CAN 应答超时） */
    APP_ERR_INVALID_CRC,      /* CRC 校验失败（如 DS18B20 CRC8 或 EEPROM CRC16 错） */
    APP_ERR_NOT_FOUND,        /* 设备/目标未找到（如拔掉 DS18B20 探头无应答） */
    APP_ERR_INVALID_RESPONSE  /* 设备响应异常（如 DS18B20 上电默认无效值 85.0℃） */
} app_err_t;

/* 将错误码转换为可读字符串 */
const char *app_err_to_str(app_err_t err);

#endif /* APP_ERR_H */

