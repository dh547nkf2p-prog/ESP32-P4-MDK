#include "wifi_mgr/wifi_mgr.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_random.h"
#include "wifi_mgr_at.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char* TAG = "wifi_mgr";

typedef enum {
    WIFI_CMD_START = 0,
    WIFI_CMD_CONNECT,
    WIFI_CMD_DISCONNECT,
    WIFI_CMD_STOP,
    WIFI_CMD_RETRY,
    WIFI_CMD_APPLY,
} wifi_cmd_id_t;

typedef struct {
    wifi_cmd_id_t id;
    bool arg;
} wifi_cmd_t;

ESP_EVENT_DEFINE_BASE(WIFI_MGR_EVENT);

static SemaphoreHandle_t s_lock;
static wifi_ap_record_t s_scan_recs[CONFIG_WIFI_MGR_SCAN_MAX_AP];
static bool s_inited;
static wifi_mgr_state_t s_state = WIFI_MGR_STATE_UNINIT;
static wifi_mgr_status_t s_status;
static esp_netif_t* s_sta_netif;

static SemaphoreHandle_t s_scan_lock;

static QueueHandle_t s_cmd_queue;
static uint32_t s_retry_count;
static uint32_t s_backoff_ms;
static bool s_suspend_auto;
static bool s_wifi_started;

/*---状态名---*/
const char* wifi_mgr_state_name(wifi_mgr_state_t state) {
    switch (state) {
        case WIFI_MGR_STATE_UNINIT:
            return "UNINIT";
        case WIFI_MGR_STATE_IDLE:
            return "IDLE";
        case WIFI_MGR_STATE_STARTING:
            return "STARTING";
        case WIFI_MGR_STATE_CONNECTING:
            return "CONNECTING";
        case WIFI_MGR_STATE_CONNECTED:
            return "CONNECTED";
        case WIFI_MGR_STATE_ONLINE:
            return "ONLINE";
        case WIFI_MGR_STATE_RECONNECT_WAIT:
            return "RECONNECT_WAIT";
        case WIFI_MGR_STATE_STOPPED:
            return "STOPPED";
        case WIFI_MGR_STATE_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}
/*---状态切换 发事件---*/
static void set_state(wifi_mgr_state_t st) {
    wifi_mgr_state_t old;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    old = s_state;
    s_state = st;
    s_status.state = st;
    snprintf(s_status.state_name, sizeof(s_status.state_name), "%s", wifi_mgr_state_name(st));
    xSemaphoreGive(s_lock);

    if (old != st) {
        ESP_LOGI(TAG, "state:%s->%s", wifi_mgr_state_name(old), wifi_mgr_state_name(st));
        esp_event_post(WIFI_MGR_EVENT, WIFI_MGR_EVENT_STATE_CHANGED, &st, sizeof(st), portMAX_DELAY);
    }
}
static void do_connect(void) {
    esp_err_t err = esp_wifi_connect();
    if (err == ESP_OK) {
        set_state(WIFI_MGR_STATE_CONNECTING);
    } else {
        ESP_LOGW(TAG, "esp_wifi_connect:%s", esp_err_to_name(err));
    }
}

static void schedule_reconnect(void) {
#if CONFIG_WIFI_MGR_MAX_RETRY > 0
    if (s_retry_count >= CONFIG_WIFI_MGR_MAX_RETRY) {
        ESP_LOGW(TAG, "max retry(%d)reached -> IDLE", CONFIG_WIFI_MGR_MAX_RETRY);
        set_state(WIFI_MGR_STATE_IDLE);
        return;
    }
#endif
    s_retry_count++;

    /*指路退避：base*2^(n-1) 失败越多 等待越久*/
    uint32_t delay = CONFIG_WIFI_MGR_RETRY_BASE_MS;
    for (uint32_t i = 1; i < s_retry_count; i++) {
        if (delay >= CONFIG_WIFI_MGR_RETRY_MAX_MS) {
            break;
        }
        delay *= 2;
    }
    /*防止因溢出变成错误的小值*/
    if (delay > CONFIG_WIFI_MGR_RETRY_MAX_MS) {
        delay = CONFIG_WIFI_MGR_RETRY_MAX_MS;
    }

    /*JITTER% 抖动0 错开多个设备被同时失败后一起重连 */
    int32_t jitter = (int32_t)(delay * CONFIG_WIFI_MGR_RETRY_JITTER_PCT / 100);
    if (jitter > 0) {
        delay = (uint32_t)((uint32_t)delay + (uint32_t)(esp_random() % (uint32_t)(2 * jitter + 1)) - jitter);
    }

    s_backoff_ms = delay;
    ESP_LOGI(TAG, "reconnect in %u ms (retry=%u)", (unsigned)delay, (unsigned)s_retry_count);
    set_state(WIFI_MGR_STATE_RECONNECT_WAIT);

    wifi_cmd_t wake = {.id = WIFI_CMD_RETRY};
    xQueueSend(s_cmd_queue, &wake, 0);
}

/*---事件处理---*/
static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START)  // STA启动
        {
            ESP_LOGI(TAG, "STA started -> connect");
            esp_wifi_connect();
            set_state(WIFI_MGR_STATE_CONNECTING);
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            const wifi_event_sta_connected_t* e = data;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            memcpy(s_status.bssid, e->bssid, 6);
            s_status.channel = e->channel;
            xSemaphoreGive(s_lock);
            set_state(WIFI_MGR_STATE_CONNECTED);
            esp_event_post(WIFI_MGR_EVENT, WIFI_MGR_EVENT_CONNECTED, NULL, 0, portMAX_DELAY);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t* e = data;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_status.last_disconnect_reason = e->reason;
            xSemaphoreGive(s_lock);
            ESP_LOGW(TAG, "disconnected,reason=%d", (int)e->reason);
            if (s_suspend_auto) {
                ESP_LOGI(TAG, "auto reconnect suspended -> IDLE");
                set_state(WIFI_MGR_STATE_IDLE);
            } else {
                schedule_reconnect();
            }
            esp_event_post(WIFI_MGR_EVENT, WIFI_MGR_EVENT_DISCONNECTED, &e->reason, sizeof(e->reason), portMAX_DELAY);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t* e = data;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(s_status.ip, sizeof(s_status.ip), IPSTR, IP2STR(&e->ip_info.ip));
        snprintf(s_status.netmask, sizeof(s_status.netmask), IPSTR, IP2STR(&e->ip_info.netmask));
        snprintf(s_status.gateway, sizeof(s_status.gateway), IPSTR, IP2STR(&e->ip_info.gw));

        xSemaphoreGive(s_lock);
        s_retry_count = 0;
        s_backoff_ms = 0;
        set_state(WIFI_MGR_STATE_ONLINE);
        esp_event_post(WIFI_MGR_EVENT, WIFI_MGR_EVENT_GOT_IP, NULL, 0, portMAX_DELAY);
    }
}
/*---work d 干活函数 + worker_task ---*/
static void do_start(void) {
    syscfg_wifi_t cfg;
    esp_err_t err = syscfg_wifi_get(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "syscfg_wifi_get:%s", esp_err_to_name(err));
        return;
    }

    // 是否启用、联网、网络名称
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.enabled = cfg.enabled;
    s_status.provisioned = (cfg.ssid[0] != '\0');
    snprintf(s_status.ssid, sizeof(s_status.ssid), "%s", cfg.ssid);
    xSemaphoreGive(s_lock);

    if (!cfg.enabled || cfg.ssid[0] == '\0') {
        ESP_LOGI(TAG, "no config / disabled -> IDLE");
        set_state(WIFI_MGR_STATE_IDLE);
        return;
    }

    set_state(WIFI_MGR_STATE_STARTING);

    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, cfg.ssid, sizeof(wc.sta.ssid));
    memcpy(wc.sta.password, cfg.password, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = (cfg.password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_config:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return;
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return;
    }
    s_wifi_started = true;

    s_suspend_auto = false;  // 允许自动重连
    s_retry_count = 0;
    s_backoff_ms = 0;
}
static void do_disconnect(bool suspend_auto) {
    s_suspend_auto = suspend_auto;
    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_disconnect:%s", esp_err_to_name(err));
    }
}

static void do_stop(void) {
    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK) {
        s_wifi_started = false;
        set_state(WIFI_MGR_STATE_STOPPED);
    } else {
        ESP_LOGW(TAG, "esp_wifi_stop:%s", esp_err_to_name(err));
    }
}

/*---worker里执行：把syscfg最新配置写到驱动->断开旧链接->让重连机制接手*/
static void do_apply(void) {
    syscfg_wifi_t cfg;

    if (syscfg_wifi_get(&cfg) != ESP_OK) {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.enabled = cfg.enabled;
    s_status.provisioned = (cfg.ssid[0] != '\0');
    snprintf(s_status.ssid, sizeof(s_status.ssid), "%s", cfg.ssid);
    xSemaphoreGive(s_lock);

    /*禁用/空配置->断开并返回IDLE*/
    if (!cfg.enabled || cfg.ssid[0] == '\0') {
        s_suspend_auto = true;
        esp_wifi_disconnect();
        set_state(WIFI_MGR_STATE_IDLE);
        return;
    }

    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, cfg.ssid, sizeof(wc.sta.ssid));
    memcpy(wc.sta.password, cfg.password, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = (cfg.password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "apply:esp_wifi_set_config:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return;
    }

    /*充值退避 -> 断开旧链接 -> DISCONNECT时间 -> schedule_reconnect -> 用新配置重连 */
    s_retry_count = 0;
    s_backoff_ms = 0;
    s_suspend_auto = false;

    if (s_state == WIFI_MGR_STATE_ONLINE || s_state == WIFI_MGR_STATE_CONNECTED) {
        esp_wifi_disconnect();
    } else if (!s_wifi_started) {
        do_start();
    } else {
        do_connect();
    }

    esp_event_post(WIFI_MGR_EVENT, WIFI_MGR_EVENT_CONFIG_CHANGED, NULL, 0, portMAX_DELAY);
}
/*--- worker:所有的主动动作都在这做---*/
static void worker_task(void* arg) {
    (void)arg;
    wifi_cmd_t cmd;
    for (;;) {
        TickType_t wait = portMAX_DELAY;

        /*在“等重连”状态 ->最多等退避时间；超时就是“该重试了”*/
        if (s_state == WIFI_MGR_STATE_RECONNECT_WAIT) {
            wait = pdMS_TO_TICKS(s_backoff_ms);
        }
        if (xQueueReceive(s_cmd_queue, &cmd, wait) != pdTRUE) {
            ESP_LOGI(TAG, "retry connect(retry=%u)", (unsigned)s_retry_count);
            do_connect();
            continue;
        }

        switch (cmd.id) {
            case WIFI_CMD_START:
                do_start();
                break;
            case WIFI_CMD_CONNECT:
                s_suspend_auto = false;
                do_connect();
                break;
            case WIFI_CMD_DISCONNECT:
                do_disconnect(cmd.arg);
                break;
            case WIFI_CMD_STOP:
                do_stop();
                break;
            case WIFI_CMD_RETRY:
                break;
            case WIFI_CMD_APPLY:
                do_apply();
                break;
            default:
                break;
        }
    }
}

esp_err_t wifi_mgr_apply_config(const syscfg_wifi_t* cfg) {
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = syscfg_wifi_set(cfg);  // 内含字段校验
    if (err != ESP_OK) {
        return err;
    }
    wifi_cmd_t cmd = {.id = WIFI_CMD_APPLY};
    return (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}
/*---Init---*/
esp_err_t wifi_mgr_init(void) {
    if (s_inited) {
        return ESP_OK;
    }
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_scan_lock == NULL) {
        s_scan_lock = xSemaphoreCreateMutex();
        if (s_scan_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    // 初始化网络接口
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
    // 创建默认事件循环
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_event_loop_create_default:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
    // 创建默认STA网络接口
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        ESP_LOGE(TAG, "create default wifi sta netif failed");
        set_state(WIFI_MGR_STATE_ERROR);
        return ESP_ERR_NO_MEM;
    }
    // 注册事件回调
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register WIFI_EVENT:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }

    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register IP_EVENT:%s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
    // 初始化wifi驱动
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init:%s(check C6 slave firmware / esp_hosted)", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
    /*配置只信syscfg，不让wifi存NVS*/
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);

    // 读取mac地址
    uint8_t mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memcpy(s_status.sta_mac, mac, 6);
        xSemaphoreGive(s_lock);
    }

    s_cmd_queue = xQueueCreate(8, sizeof(wifi_cmd_t));
    if (s_cmd_queue == NULL) {
        set_state(WIFI_MGR_STATE_ERROR);  // 创建失败
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(worker_task, "wifi_worker", CONFIG_WIFI_MGR_TASK_STACK, NULL, CONFIG_WIFI_MGR_TASK_PRIO, NULL) !=
        pdPASS) {
        set_state(WIFI_MGR_STATE_ERROR);
        return ESP_ERR_NO_MEM;
    }

    s_inited = true;
#if CONFIG_WIFI_MGR_ATCMD_ENABLE
    wifi_mgr_at_register();
#endif
    set_state(WIFI_MGR_STATE_IDLE);
    ESP_LOGI(TAG, "initialized");
    return ESP_OK;
}
/*--statrt---*/
esp_err_t wifi_mgr_start(void) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.id = WIFI_CMD_START};
    return (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}
esp_err_t wifi_mgr_connect(void) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.id = WIFI_CMD_CONNECT};
    return (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}
esp_err_t wifi_mgr_disconnect(bool suspend_auto) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.id = WIFI_CMD_DISCONNECT, .arg = suspend_auto};
    return (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_mgr_stop(void) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.id = WIFI_CMD_STOP};
    return (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}
/*---status---*/
esp_err_t wifi_mgr_get_status(wifi_mgr_status_t* out) {
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    if (s_state == WIFI_MGR_STATE_CONNECTED || s_state == WIFI_MGR_STATE_ONLINE) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            out->rssi = ap.rssi;
        }
    }

    xSemaphoreGive(s_lock);
    return ESP_OK;
}

/*---扫描---*/
esp_err_t wifi_mgr_scan(uint32_t timeout_ms, wifi_mgr_ap_info_t* out, size_t max, size_t* count) {
    if (out == NULL || count == NULL || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_inited || s_scan_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        timeout_ms = CONFIG_WIFI_MGR_SCAN_TIMEOUT_MS;
    }
    (void)timeout_ms;

    /*只允许一个扫描：拿不到锁=忙*/
    if (xSemaphoreTake(s_scan_lock, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    wifi_scan_config_t scfg = {0};
    esp_err_t err = esp_wifi_scan_start(&scfg, true); /*阻塞到扫完*/
    if (err != ESP_OK) {
        xSemaphoreGive(s_scan_lock);
        return err;
    }

    uint16_t num = CONFIG_WIFI_MGR_SCAN_MAX_AP;
    err = esp_wifi_scan_get_ap_records(&num, s_scan_recs);
    if (err != ESP_OK) {
        xSemaphoreGive(s_scan_lock);
        return err;
    }

    size_t n = (num < max) ? num : max;
    for (size_t i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        for (size_t j = 0; j < 32 && s_scan_recs[i].ssid[j] != '\0'; j++) {
            char c = (char)s_scan_recs[i].ssid[j];
            out[i].ssid[j] = (c >= 0x20 && c != 0x7F) ? c : '?';
        }
        memcpy(out[i].bssid, s_scan_recs[i].bssid, 6);   // MAC
        out[i].channel = s_scan_recs[i].primary;         // 信道
        out[i].rssi = s_scan_recs[i].rssi;               // 信号强度
        out[i].auth = (uint8_t)s_scan_recs[i].authmode;  // 加密认证方式
    }
    *count = n;

    xSemaphoreGive(s_scan_lock);
    return ESP_OK;
}