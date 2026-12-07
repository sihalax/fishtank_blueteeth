#ifndef APP_ERR_H
#define APP_ERR_H

/*
 * 通用应用层错误码定义（参考 GustavoPellanda/IOT_Fish_Tank 改造，脱离平台 SDK）。
 */
typedef enum {
    APP_OK = 0,
    APP_FAIL,
    APP_ERR_INVALID_ARG,
    APP_ERR_INVALID_STATE,
    APP_ERR_TIMEOUT,
    APP_ERR_NO_MEM,
    APP_ERR_INVALID_CRC,
    APP_ERR_NOT_FOUND,
    APP_ERR_INVALID_RESPONSE
} app_err_t;

/* 将错误码转换为可读字符串 */
const char *app_err_to_str(app_err_t err);

#endif /* APP_ERR_H */
