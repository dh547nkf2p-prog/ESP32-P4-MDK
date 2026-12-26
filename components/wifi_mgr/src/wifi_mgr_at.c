#include "wifi_mgr_at.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atcmd/atcmd.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "sdkconfig.h"

#include "wifi_mgr/wifi_mgr.h"

static const char* TAG = "wifi_mgr_at";

/*错误码*/
#define ERR_INVALID_ARG 1001
#define ERR_INVALID_SSID 1002
#define ERR_INVALID_KEY 1003
#define ERR_NOT_CONFIGURED 1004
#define ERR_SAVE_FAILED 1005
#define ERR_BUSY 1006
#define ERR_NOT_READY 1007
#define ERR_TIMEOUT 1008
#define ERR_UNSUPPORTED 1009

/*失败：先回+WIFI：ERR=<code>,text,再返回非OK->补一句ERROR*/
static esp_err_t fail(int code, const char* text) {
    atcmd_reply("+WIFI: ERR=%d,%s", code, text);
    return ESP_ERR_INVALID_ARG;
}

static const char* auth_name(uint8_t a) {
    switch (a) {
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
        default:
            return "UNKNOWN";
    }
}

/*---AT+WIFI?   /    WT+WIFI=<ssi>,<key>---*/
static esp_err_t cmd_wifi(atcmd_mode_t mode, int argc, char* argv[]) {
    if (mode == ATCMD_MODE_QUERY) {
        wifi_mgr_status_t st;
        wifi_mgr_get_status(&st);
        atcmd_reply("+WIFI: STATE=%s", st.state_name);
        atcmd_reply("+WIFI: SSID=\"%s\"", st.ssid);
        atcmd_reply("+WIFI: IP=%s", st.ip[0] != '\0' ? st.ip : "0.0.0.0");
        atcmd_reply("+WIFI: RSSI=%d", (int)st.rssi);
        atcmd_reply("+WIFI: REASON=%u", (unsigned)st.last_disconnect_reason);
        return ESP_OK;
    }

    if (mode != ATCMD_MODE_SET) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    if (argc < 1 || argc > 2) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }

    const char* ssid = argv[0];
    const char* key = (argc == 2) ? argv[1] : "";

    size_t sl = strlen(ssid);
    if (sl == 0 || sl > 32) {
        return fail(ERR_INVALID_SSID, "INVALID_SSID");
    }
    for (size_t i = 0; i < sl; i++) {
        unsigned char c = (unsigned char)ssid[i];
        if (c < 0x20 || c == 0x7F) {
            return fail(ERR_INVALID_SSID, "INVALID_SSID");
        }
    }

    size_t kl = strlen(key);
    if (kl != 0) {
        bool ok = (kl >= 8 && kl <= 63);
        if (!ok && kl == 64) {
            ok = true;
            for (size_t i = 0; i < 64; i++) {
                char c = key[i];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            return fail(ERR_INVALID_KEY, "INVALID_KEY");
        }
    }
    syscfg_wifi_t cfg;
    if (syscfg_wifi_get(&cfg) != ESP_OK) {
        memset(&cfg, 0, sizeof(cfg));
        snprintf(cfg.country_code, sizeof(cfg.country_code), "%s", CONFIG_SYS_CFG_DEFAULT_COUNTRY);
    }
    cfg.enabled = true;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", ssid);
    snprintf(cfg.password, sizeof(cfg.password), "%s", key);

    if (wifi_mgr_apply_config(&cfg) != ESP_OK) {
        return fail(ERR_SAVE_FAILED, "SAVE_FAILED");
    }
    return ESP_OK;
}

/*---AT+WIFICFG?---*/
static esp_err_t cmd_wificfg(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    syscfg_wifi_t w;
    syscfg_system_t s;
    if (syscfg_wifi_get(&w) != ESP_OK || syscfg_system_get(&s) != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }

    atcmd_reply("+WIFICFG: ENABLED=%d", (int)w.enabled);
    atcmd_reply("+WIFICFG: SSID=\"%s\"", w.ssid);
    atcmd_reply("+WIFICFG: KEY=%s", w.password[0] != '\0' ? "***" : "");
    atcmd_reply("+WIFICFG: HOSTNAME=%s", s.hostname);
    return ESP_OK;
}

/*---AT+WIFIEN=<0|1>  /  AT+WIFIEN?---*/
static esp_err_t cmd_wifien(atcmd_mode_t mode, int argc, char* argv[]) {
    syscfg_wifi_t w;
    if (mode == ATCMD_MODE_QUERY) {
        if (syscfg_wifi_get(&w) != ESP_OK) {
            return fail(ERR_NOT_READY, "NOT_READY");
        }
        atcmd_reply("+WIFIEN: ENABLED=%d", (int)w.enabled);
        return ESP_OK;
    }
    if (mode != ATCMD_MODE_SET || argc != 1) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    int v = atoi(argv[0]);
    if (v != 0 && v != 1) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    if (syscfg_wifi_get(&w) != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }
    w.enabled = (v != 0);
    if (wifi_mgr_apply_config(&w) != ESP_OK) {
        return fail(ERR_SAVE_FAILED, "SAVE_FAILED");
    }
    return ESP_OK;
}
/*---AT+WIFICONN---*/
static esp_err_t cmd_wificonn(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    syscfg_wifi_t w;
    if (syscfg_wifi_get(&w) != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }
    if (w.ssid[0] == '\0') {
        return fail(ERR_NOT_CONFIGURED, "NOT_CONFIGURED");
    }
    if (wifi_mgr_connect() != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }
    return ESP_OK;
}

/*---AT+WIFIDISCONN---*/
static esp_err_t cmd_wifidisconn(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    if (wifi_mgr_disconnect(true) != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }
    return ESP_OK;
}

/*---AT+WIFISCAN[=<timeout_s>]---*/
static wifi_mgr_ap_info_t s_ap[CONFIG_WIFI_MGR_SCAN_MAX_AP];  // 不放在栈上
static esp_err_t cmd_wifiscan(atcmd_mode_t mode, int argc, char* argv[]) {
    if (mode != ATCMD_MODE_EXEC && mode != ATCMD_MODE_SET) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    uint32_t timeout_ms = 0;
    if (mode == ATCMD_MODE_SET) {
        if (argc != 1) {
            return fail(ERR_INVALID_ARG, "INVALID_ARG");
        }
        int sec = atoi(argv[0]);
        if (sec <= 0 || sec > 60) {
            return fail(ERR_INVALID_ARG, "INVALID_ARG");
        }
        timeout_ms = (uint32_t)sec * 1000u;
    }

    size_t cnt = 0;
    esp_err_t err = wifi_mgr_scan(timeout_ms, s_ap, CONFIG_WIFI_MGR_SCAN_MAX_AP, &cnt);
    if (err == ESP_ERR_INVALID_STATE) {
        return fail(ERR_BUSY, "BUSY");
    }
    if (err != ESP_OK) {
        return fail(ERR_NOT_READY, "NOT_READY");
    }

    for (size_t i = 0; i < cnt; i++) {
        atcmd_reply("+WIFISCAN: IDX=%u,SSID=\"%s\",RSSI=%d,AUTH=%s,CH=%u,BSSID=%02X:%02X:%02X:%02X:%02X:%02X",
                    (unsigned)(i + 1), s_ap[i].ssid, (int)s_ap[i].rssi, auth_name(s_ap[i].auth),
                    (unsigned)s_ap[i].channel, s_ap[i].bssid[0], s_ap[i].bssid[1], s_ap[i].bssid[2], s_ap[i].bssid[3],
                    s_ap[i].bssid[4], s_ap[i].bssid[5]);
    }
    return ESP_OK;
}
/*---AT_WIFIRESET---*/
static esp_err_t cmd_wifireset(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }
    if (syscfg_reset_defaults() != ESP_OK) {
        return fail(ERR_SAVE_FAILED, "SAVE_FAILED");
    }

    syscfg_wifi_t w;
    if (syscfg_wifi_get(&w) == ESP_OK) {
        wifi_mgr_apply_config(&w);  // 默认=禁用->断开并会IDLE
    }
    return ESP_OK;
}

/*---AT+WIFISTAT?---*/
static esp_err_t cmd_wifistat(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }

    wifi_mgr_status_t st;
    wifi_mgr_get_status(&st);

    atcmd_reply("+WIFISTAT: STATE=%s", st.state_name);
    atcmd_reply("+WIFISTAT: BSSID=%02X:%02X:%02X:%02X:%02X:%02X", st.bssid[0], st.bssid[1], st.bssid[2], st.bssid[3],
                st.bssid[4], st.bssid[5]);
    atcmd_reply("+WIFISTAT: CHANNEL=%u", (unsigned)st.channel);
    atcmd_reply("+WIFISTAT: RSSI=%d", (int)st.rssi);
    atcmd_reply("+WIFISTAT: IP=%s", st.ip[0] != '\0' ? st.ip : "0.0.0.0");
    atcmd_reply("+WIFISTAT: MASK=%s", st.netmask[0] != '\0' ? st.netmask : "0.0.0.0");
    atcmd_reply("+WIFISTAT: GW=%s", st.gateway[0] != '\0' ? st.gateway : "0.0.0.0");
    atcmd_reply("+WIFISTAT: RETRY=%u", (unsigned)st.retry_count);
    atcmd_reply("+WIFISTAT: REASON=%u", (unsigned)st.last_disconnect_reason);
    atcmd_reply("+WIFISTAT: MAC=%02X:%02X:%02X:%02X:%02X:%02X", st.sta_mac[0], st.sta_mac[1], st.sta_mac[2],
                st.sta_mac[3], st.sta_mac[4], st.sta_mac[5]);

    return ESP_OK;
}

/*---AT+WIFIMAC?---*/
static esp_err_t cmd_wifimac(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        return fail(ERR_INVALID_ARG, "INVALID_ARG");
    }

    wifi_mgr_status_t st;
    wifi_mgr_get_status(&st);
    atcmd_reply("+WIFIMAC: %02X:%02X:%02X:%02X:%02X:%02X", st.sta_mac[0], st.sta_mac[1], st.sta_mac[2], st.sta_mac[3],
                st.sta_mac[4], st.sta_mac[5]);
    return ESP_OK;
}

/*---命令表---*/
static const atcmd_cmd_t s_cmd[] = {
    {"+WIFI", cmd_wifi, "状态: AT+WIFI?;设凭证: AT+WIFI=<ssid>,<key>"},
    {"+WIFICFG", cmd_wificfg, "查询已保存配置: AT_WIFICFG?"},
    {"+WIFIEN", cmd_wifien, "自动连接开关: AT+WIFIEN=<0|1>;查询: AT+WIFIEN?"},
    {"+WIFICONN", cmd_wificonn, "用已保存配置连接: AT+WIFICONN"},
    {"+WIFIDISCONN", cmd_wifidisconn, "断开并暂停自动重连 AT+WIFIDISCONN"},
    {"+WIFISCAN", cmd_wifiscan, "扫描 AP: AT+WIFISCAN[=<秒>]"},
    {"+WIFIRESET", cmd_wifireset, "恢复 WIFI 默认配置: AT+WIFIRESET"},
    {"+WIFISTAT", cmd_wifistat, "查询详细状态: AT+WIFISTAT?"},
    {"+WIFIMAC", cmd_wifimac, "查询 STA MAC: AT+WIFIMAC?"},
};

/*---URC---*/
static void on_wifi_mgr_ev(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg;
    (void)base;

#if CONFIG_WIFI_MGR_URC_ENABLE
    if (id == WIFI_MGR_EVENT_STATE_CHANGED) {
        wifi_mgr_state_t s = *(const wifi_mgr_state_t*)data;
        wifi_mgr_status_t st;
        wifi_mgr_get_status(&st);
        if (s == WIFI_MGR_STATE_CONNECTING) {
            atcmd_urc("+WIFI: STATE=CONNECTING,SSID=\"%s\"", st.ssid);
        } else if (s == WIFI_MGR_STATE_ONLINE) {
            atcmd_urc("+WIFI: ONLINE,SSID=\"%s\",IP=%s,RSSI=%d", st.ssid, st.ip, (int)st.rssi);
        } else if (s == WIFI_MGR_STATE_IDLE) {
            atcmd_urc("+WIFI: STATE=IDLE");
        }
    } else if (id == WIFI_MGR_EVENT_DISCONNECTED) {
        uint8_t reason = *(const uint8_t*)data;
        atcmd_urc("+WIFI: DISCONNECTED,REASON=%u", (unsigned)reason);
    }
#endif
}

esp_err_t wifi_mgr_at_register(void) {
    for (size_t i = 0; i < sizeof(s_cmd) / sizeof(s_cmd[0]); i++) {
        esp_err_t err = atcmd_register(&s_cmd[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: %s", s_cmd[i].name, esp_err_to_name(err));
            return err;
        }
    }
    esp_event_handler_register(WIFI_MGR_EVENT, ESP_EVENT_ANY_ID, on_wifi_mgr_ev, NULL);
    return ESP_OK;
}
