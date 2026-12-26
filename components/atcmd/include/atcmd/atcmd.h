#pragma once

#include <sys/_intsup.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*公共输出接口*/
void atcmd_reply(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void atcmd_reply_ok(void);
void atcmd_reply_error(void);
void atcmd_urc(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

typedef enum {
    ATCMD_MODE_EXEC = 0,
    ATCMD_MODE_SET,
    ATCMD_MODE_QUERY,
    ATCMD_MODE_TEST,
} atcmd_mode_t;

typedef esp_err_t (*atcmd_handler_t)(atcmd_mode_t mode, int argc, char* argv[]);

typedef struct {
    const char* name;
    atcmd_handler_t handler;
    const char* help;
} atcmd_cmd_t;

esp_err_t atcmd_start(void);

esp_err_t atcmd_register(const atcmd_cmd_t* cmd);

#ifdef __cplusplus
}
#endif
