#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define APP_CFG_SSID_MAX_LEN 32
#define APP_CFG_PASSWORD_MAX_LEN 64

/** Wi-Fi 运行期配置（不含 IP/RSSI 等运行态数据） */
typedef struct {
    bool auto_connect;
    char ssid[APP_CFG_SSID_MAX_LEN + 1];
    char password[APP_CFG_PASSWORD_MAX_LEN + 1];
} app_cfg_wifi_t;

typedef enum {
    APP_CFG_STATE_NORMAL = 0,
    APP_CFG_STATE_DEFAULTS,
    APP_CFG_STATE_CORRUPT,
    APP_CFG_STATE_READ_ONLY,
} app_cfg_state_t;

typedef enum {
    APP_CFG_VALIDATE_OK = 0,
    APP_CFG_VALIDATE_INVALID_ARG,
    APP_CFG_VALIDATE_INVALID_SSID,
    APP_CFG_VALIDATE_INVALID_PASSWORD,
    APP_CFG_VALIDATE_INVALID_COMBINATION,
} app_cfg_validate_result_t;

/** 初始化并加载配置；幂等。 */
esp_err_t app_cfg_init(void);

bool app_cfg_is_ready(void);

app_cfg_state_t app_cfg_get_state(void);

const char* app_cfg_state_name(app_cfg_state_t state);

esp_err_t app_cfg_wifi_get(app_cfg_wifi_t* out);

/** 校验、持久化并原子替换 Wi-Fi 配置。 */
esp_err_t app_cfg_wifi_set(const app_cfg_wifi_t* cfg);

app_cfg_validate_result_t app_cfg_wifi_validate(const app_cfg_wifi_t* cfg);

const char* app_cfg_validate_result_name(app_cfg_validate_result_t result);

void app_cfg_wifi_defaults(app_cfg_wifi_t* out);

/** 恢复默认配置。 */
esp_err_t app_cfg_reset_defaults(void);

#ifdef __cplusplus
}
#endif
