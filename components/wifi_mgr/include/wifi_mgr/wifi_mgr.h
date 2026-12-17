#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_MGR_STATE_UNINIT = 0,
    WIFI_MGR_STATE_IDLE,
    WIFI_MGR_STATE_STARTING,
    WIFI_MGR_STATE_CONNECTING,
    WIFI_MGR_STATE_CONNECTED,
    WIFI_MGR_STATE_ONLINE,
    WIFI_MGR_STATE_RECONNECT_WAIT,
    WIFI_MGR_STATE_AP_READY,
    WIFI_MGR_STATE_STOPPED,
    WIFI_MGR_STATE_ERROR,
} wifi_mgr_state_t;

typedef struct {
    wifi_mgr_state_t state;
    bool sta_connected;
    bool sta_online;
    bool ap_started;
    char ssid[33];
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi;
    int last_disconnect_reason;
    uint32_t retry_count;
    char ip[16];
    uint8_t mac[6];
} wifi_mgr_status_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    uint8_t authmode; /* wifi_auth_mode_t 数值 */
    uint8_t bssid[6];
} wifi_mgr_ap_info_t;

/** 初始化 Wi-Fi（按 Kconfig 选择 STA / AP / APSTA）。调用前必须完成 nvs_flash_init()。 */
esp_err_t wifi_mgr_init(void);

/** 按 Kconfig 模式配置并启动 Wi-Fi。 */
esp_err_t wifi_mgr_start(void);

/** 停止 Wi-Fi。 */
esp_err_t wifi_mgr_stop(void);

/** 重新读取 app_cfg 并应用到当前模式（用于 AT 修改 SSID/KEY 后重连）。 */
esp_err_t wifi_mgr_apply_config(void);

/** 主动连接 STA（清除手动断开暂停状态）。 */
esp_err_t wifi_mgr_connect(void);

/** 主动断开 STA 并暂停自动重连。 */
esp_err_t wifi_mgr_disconnect(void);

/** 获取当前状态快照。 */
esp_err_t wifi_mgr_get_status(wifi_mgr_status_t* out);

/** 扫描附近 AP，结果写入 out，最多 max 条。 */
esp_err_t wifi_mgr_scan(wifi_mgr_ap_info_t* out, size_t max, size_t* count, uint32_t timeout_ms);

const char* wifi_mgr_state_name(wifi_mgr_state_t state);

#ifdef __cplusplus
}
#endif
