#pragma once

#include <sys/_intsup.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ATCMD_MODE_EXEC = 0,
    ATCMD_MODE_SET,
    ATCMD_MODE_QUERY,
    ATCMD_MODE_TEST,
} atcmd_mode_t;

typedef esp_err_t (*atcmd_handler_t)(atcmd_mode_t mode, int argc, char *argv[]);

typedef struct {
    const char* name;
    atcmd_handler_t handler;
    const char* help;
} atcmd_cmd_t;

esp_err_t atcmd_start(void);

esp_err_t atcmd_register(const atcmd_cmd_t* cmd);

/** 输出一行应答（自动加 \r\n 包裹）。 */
void atcmd_reply(const char* fmt, ...);

/** 输出异步通知（URC），格式同应答行。 */
void atcmd_urc(const char* fmt, ...);

void atcmd_reply_ok(void);

void atcmd_reply_error(void);

#ifdef __cplusplus
}
#endif
