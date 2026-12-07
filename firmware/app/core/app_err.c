#include "core/app_err.h"

/*
 * 错误码字符串映射实现（参考 GustavoPellanda/IOT_Fish_Tank 改造，纯 C 实现）。
 */
const char *app_err_to_str(app_err_t err)
{
    switch (err) {
        case APP_OK:
            return "APP_OK";
        case APP_FAIL:
            return "APP_FAIL";
        case APP_ERR_INVALID_ARG:
            return "APP_ERR_INVALID_ARG";
        case APP_ERR_INVALID_STATE:
            return "APP_ERR_INVALID_STATE";
        case APP_ERR_TIMEOUT:
            return "APP_ERR_TIMEOUT";
        case APP_ERR_NO_MEM:
            return "APP_ERR_NO_MEM";
        case APP_ERR_INVALID_CRC:
            return "APP_ERR_INVALID_CRC";
        case APP_ERR_NOT_FOUND:
            return "APP_ERR_NOT_FOUND";
        case APP_ERR_INVALID_RESPONSE:
            return "APP_ERR_INVALID_RESPONSE";
        default:
            return "APP_ERR_UNKNOWN";
    }
}
