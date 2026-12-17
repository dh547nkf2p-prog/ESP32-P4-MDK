#include "wifi_mgr_at.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_cfg/app_cfg.h"
#include "atcmd/atcmd.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_wifi_types.h"
#include "sdkconfig.h"
#include "wifi_mgr/wifi_mgr.h"

static const char* TAG = "wifi_mgr_at";

static void reply_error_code(int code, const char* text) { atcmd_reply("+WIFI: ERR=%d,%s", code, text); }

static const char* auth_mode_name(uint8_t mode) {
    switch ((wifi_auth_mode_t)mode) {
        case WIFI_AUTH_OPEN:
            return "OPEN";
        case WIFI_AUTH_WEP:
            return "WEP";
        case WIFI_AUTH_WPA_PSK:
            return "WPA_PSK";
        case WIFI_AUTH_WPA2_PSK:
            return "WPA2_PSK";
        case WIFI_AUTH_WPA_WPA2_PSK:
            return "WPA_WPA2_PSK";
        case WIFI_AUTH_WPA2_ENTERPRISE:
            return "WPA2_ENTERPRISE";
        case WIFI_AUTH_WPA3_PSK:
            return "WPA3_PSK";
        case WIFI_AUTH_WPA2_WPA3_PSK:
            return "WPA2_WPA3_PSK";
        case WIFI_AUTH_WAPI_PSK:
            return "WAPI_PSK";
        default:
            return "UNKNOWN";
    }
}

static esp_err_t validate_and_save(app_cfg_wifi_t* cfg) {
    app_cfg_validate_result_t v = app_cfg_wifi_validate(cfg);
    switch (v) {
        case APP_CFG_VALIDATE_OK:
            break;
        case APP_CFG_VALIDATE_INVALID_SSID:
            reply_error_code(1002, "INVALID_SSID");
            return ESP_ERR_INVALID_ARG;
        case APP_CFG_VALIDATE_INVALID_PASSWORD:
            reply_error_code(1003, "INVALID_PASSWORD");
            return ESP_ERR_INVALID_ARG;
        default:
            reply_error_code(1001, "INVALID_ARG");
            return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = app_cfg_wifi_set(cfg);
    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_SUPPORTED) {
            reply_error_code(1009, "UNSUPPORTED");
        } else {
            reply_error_code(1005, "SAVE_FAILED");
        }
        return err;
    }

    err = wifi_mgr_apply_config();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "apply config failed: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

static esp_err_t cmd_wifi(atcmd_mode_t mode, int argc, char* argv[]) {
    if (mode == ATCMD_MODE_QUERY) {
        app_cfg_wifi_t cfg;
        esp_err_t err = app_cfg_wifi_get(&cfg);
        if (err != ESP_OK) {
            reply_error_code(1007, "NOT_READY");
            return err;
        }
        wifi_mgr_status_t st;
        if (wifi_mgr_get_status(&st) != ESP_OK) {
            memset(&st, 0, sizeof(st));
            st.state = WIFI_MGR_STATE_UNINIT;
        }
        atcmd_reply("+WIFI: STATE=%s", wifi_mgr_state_name(st.state));
        atcmd_reply("+WIFI: CONFIGURED=%d", cfg.ssid[0] != '\0');
        atcmd_reply("+WIFI: AUTO_CONNECT=%d", cfg.auto_connect);
        if (cfg.ssid[0] != '\0') {
            atcmd_reply("+WIFI: SSID=\"%s\"", cfg.ssid);
        }
        if (st.sta_online) {
            atcmd_reply("+WIFI: IP=%s", st.ip);
        }
        if (st.sta_connected) {
            atcmd_reply("+WIFI: RSSI=%d", st.rssi);
        }
        if (st.last_disconnect_reason != 0) {
            atcmd_reply("+WIFI: REASON=%d", st.last_disconnect_reason);
        }
        return ESP_OK;
    }

    if (mode != ATCMD_MODE_SET) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    if (argc != 2) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    if (argv[0][0] == '\0' || strlen(argv[0]) > APP_CFG_SSID_MAX_LEN) {
        reply_error_code(1002, "INVALID_SSID");
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(argv[1]) > APP_CFG_PASSWORD_MAX_LEN) {
        reply_error_code(1003, "INVALID_PASSWORD");
        return ESP_ERR_INVALID_ARG;
    }

    app_cfg_wifi_t cfg;
    if (app_cfg_wifi_get(&cfg) != ESP_OK) {
        app_cfg_wifi_defaults(&cfg);
    }
    memset(cfg.ssid, 0, sizeof(cfg.ssid));
    memset(cfg.password, 0, sizeof(cfg.password));
    memcpy(cfg.ssid, argv[0], strlen(argv[0]));
    memcpy(cfg.password, argv[1], strlen(argv[1]));
    return validate_and_save(&cfg);
}

static esp_err_t cmd_wificfg(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }

    app_cfg_wifi_t cfg;
    esp_err_t err = app_cfg_wifi_get(&cfg);
    if (err != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
        return err;
    }
    atcmd_reply("+WIFICFG: AUTO_CONNECT=%d", cfg.auto_connect);
    atcmd_reply("+WIFICFG: SSID=\"%s\"", cfg.ssid);
    atcmd_reply("+WIFICFG: KEY=%s", cfg.password[0] != '\0' ? "***" : "");
    return ESP_OK;
}

static esp_err_t cmd_wifistat(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }

    wifi_mgr_status_t st;
    if (wifi_mgr_get_status(&st) != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
        return ESP_ERR_INVALID_STATE;
    }
    atcmd_reply("+WIFISTAT: STATE=%s", wifi_mgr_state_name(st.state));
    atcmd_reply("+WIFISTAT: AP_STARTED=%d", st.ap_started);
    atcmd_reply("+WIFISTAT: STA_CONNECTED=%d", st.sta_connected);
    atcmd_reply("+WIFISTAT: STA_ONLINE=%d", st.sta_online);
    atcmd_reply("+WIFISTAT: SSID=\"%s\"", st.ssid);
    atcmd_reply("+WIFISTAT: BSSID=%02X:%02X:%02X:%02X:%02X:%02X", st.bssid[0], st.bssid[1], st.bssid[2], st.bssid[3],
                st.bssid[4], st.bssid[5]);
    atcmd_reply("+WIFISTAT: CHANNEL=%u", (unsigned)st.channel);
    atcmd_reply("+WIFISTAT: RSSI=%d", st.rssi);
    atcmd_reply("+WIFISTAT: IP=%s", st.ip);
    atcmd_reply("+WIFISTAT: MAC=%02X:%02X:%02X:%02X:%02X:%02X", st.mac[0], st.mac[1], st.mac[2], st.mac[3], st.mac[4],
                st.mac[5]);
    atcmd_reply("+WIFISTAT: RETRY=%u", (unsigned)st.retry_count);
    atcmd_reply("+WIFISTAT: REASON=%d", st.last_disconnect_reason);
    return ESP_OK;
}

static esp_err_t cmd_wifimac(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    wifi_mgr_status_t st;
    if (wifi_mgr_get_status(&st) != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
        return ESP_ERR_INVALID_STATE;
    }
    atcmd_reply("+WIFIMAC: %02X:%02X:%02X:%02X:%02X:%02X", st.mac[0], st.mac[1], st.mac[2], st.mac[3], st.mac[4],
                st.mac[5]);
    return ESP_OK;
}

static esp_err_t cmd_wifiscan(atcmd_mode_t mode, int argc, char* argv[]) {
    if (mode != ATCMD_MODE_EXEC && mode != ATCMD_MODE_SET) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    if (mode == ATCMD_MODE_SET && argc != 1) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t timeout_ms = CONFIG_WIFI_MGR_SCAN_TIMEOUT_MS;
    if (mode == ATCMD_MODE_SET) {
        int seconds = atoi(argv[0]);
        if (seconds < 1 || seconds > 30) {
            reply_error_code(1001, "INVALID_ARG");
            return ESP_ERR_INVALID_ARG;
        }
        timeout_ms = (uint32_t)seconds * 1000U;
    }

    wifi_mgr_ap_info_t aps[CONFIG_WIFI_MGR_SCAN_MAX_AP];
    size_t count = 0;
    esp_err_t err = wifi_mgr_scan(aps, CONFIG_WIFI_MGR_SCAN_MAX_AP, &count, timeout_ms);
    if (err != ESP_OK) {
        if (err == ESP_ERR_TIMEOUT) {
            reply_error_code(1008, "TIMEOUT");
        } else if (err == ESP_ERR_NOT_SUPPORTED) {
            reply_error_code(1009, "UNSUPPORTED");
        } else if (err == ESP_ERR_INVALID_STATE) {
            reply_error_code(1006, "BUSY");
        } else {
            reply_error_code(1007, "NOT_READY");
        }
        return err;
    }

    for (size_t i = 0; i < count; i++) {
        atcmd_reply("+WIFISCAN: IDX=%u,SSID=\"%s\",RSSI=%d,AUTH=%s,CH=%u,BSSID=%02X:%02X:%02X:%02X:%02X:%02X",
                    (unsigned)(i + 1), aps[i].ssid, aps[i].rssi, auth_mode_name(aps[i].authmode),
                    (unsigned)aps[i].channel, aps[i].bssid[0], aps[i].bssid[1], aps[i].bssid[2], aps[i].bssid[3],
                    aps[i].bssid[4], aps[i].bssid[5]);
    }
    return ESP_OK;
}

static esp_err_t cmd_wifireset(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = app_cfg_reset_defaults();
    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_SUPPORTED) {
            reply_error_code(1009, "UNSUPPORTED");
        } else {
            reply_error_code(1005, "SAVE_FAILED");
        }
        return err;
    }
    err = wifi_mgr_apply_config();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "apply config failed: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

static esp_err_t cmd_wifien(atcmd_mode_t mode, int argc, char* argv[]) {
    app_cfg_wifi_t cfg;
    esp_err_t err = app_cfg_wifi_get(&cfg);
    if (err != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
        return err;
    }

    if (mode == ATCMD_MODE_QUERY) {
        atcmd_reply("+WIFIEN: %d", cfg.auto_connect ? 1 : 0);
        return ESP_OK;
    }
    if (mode != ATCMD_MODE_SET || argc != 1 || (strcmp(argv[0], "0") != 0 && strcmp(argv[0], "1") != 0)) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }

    cfg.auto_connect = (argv[0][0] == '1');
    return validate_and_save(&cfg);
}

static esp_err_t cmd_wificonn(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = wifi_mgr_connect();
    if (err != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
    }
    return err;
}

static esp_err_t cmd_wifidisconn(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        reply_error_code(1001, "INVALID_ARG");
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = wifi_mgr_disconnect();
    if (err != ESP_OK) {
        reply_error_code(1007, "NOT_READY");
    }
    return err;
}

static const atcmd_cmd_t s_wifi_cmds[] = {
    {"+WIFI", cmd_wifi, "设置/查询 WiFi: AT+WIFI=\"ssid\",\"key\" | AT+WIFI?"},
    {"+WIFICFG", cmd_wificfg, "查询已保存 WiFi 配置: AT+WIFICFG?"},
    {"+WIFISTAT", cmd_wifistat, "查询 WiFi 详细状态: AT+WIFISTAT?"},
    {"+WIFIMAC", cmd_wifimac, "查询 MAC 地址: AT+WIFIMAC?"},
    {"+WIFISCAN", cmd_wifiscan, "扫描 AP: AT+WIFISCAN[=<超时秒>]"},
    {"+WIFIRESET", cmd_wifireset, "恢复默认 WiFi 配置: AT+WIFIRESET"},
    {"+WIFIEN", cmd_wifien, "设置/查询自动连接: AT+WIFIEN=0|1 | AT+WIFIEN?"},
    {"+WIFICONN", cmd_wificonn, "连接 WiFi: AT+WIFICONN"},
    {"+WIFIDISCONN", cmd_wifidisconn, "断开 WiFi: AT+WIFIDISCONN"},
};

esp_err_t wifi_mgr_at_register(void) {
    for (size_t i = 0; i < sizeof(s_wifi_cmds) / sizeof(s_wifi_cmds[0]); i++) {
        esp_err_t err = atcmd_register(&s_wifi_cmds[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
