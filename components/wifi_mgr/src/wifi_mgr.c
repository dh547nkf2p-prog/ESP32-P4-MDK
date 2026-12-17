#include "wifi_mgr/wifi_mgr.h"

#include <inttypes.h>
#include <string.h>

#include "app_cfg/app_cfg.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#if CONFIG_ATCMD_ENABLE
#include "atcmd/atcmd.h"
#include "wifi_mgr_at.h"
#endif

#if defined(CONFIG_WIFI_MGR_MODE_AP)
#define WIFI_MGR_HAS_STA 0
#define WIFI_MGR_HAS_AP 1
#elif defined(CONFIG_WIFI_MGR_MODE_APSTA)
#define WIFI_MGR_HAS_STA 1
#define WIFI_MGR_HAS_AP 1
#else
#define WIFI_MGR_HAS_STA 1
#define WIFI_MGR_HAS_AP 0
#endif

#if CONFIG_ATCMD_ENABLE && CONFIG_WIFI_MGR_URC_ENABLE
#define WIFI_MGR_URC(...) atcmd_urc(__VA_ARGS__)
#else
#define WIFI_MGR_URC(...) ((void)0)
#endif

#if WIFI_MGR_HAS_STA
#define WIFI_MGR_SCAN_DONE_BIT BIT0
#endif

static const char* TAG = "wifi_mgr";

static bool s_inited;
static bool s_started;
static bool s_sta_configured;
static bool s_sta_auto_connect;
static bool s_sta_connected;
static bool s_sta_suspended;
static bool s_apply_pending;
static wifi_mgr_status_t s_status;
static SemaphoreHandle_t s_status_mutex;
#if WIFI_MGR_HAS_STA
static esp_netif_t* s_sta_netif;
#endif
#if WIFI_MGR_HAS_AP
static esp_netif_t* s_ap_netif;
#endif
static esp_event_handler_instance_t s_wifi_evt;
static esp_event_handler_instance_t s_ip_evt;
static esp_timer_handle_t s_reconnect_timer;
#if WIFI_MGR_HAS_STA
static SemaphoreHandle_t s_scan_mutex;
static EventGroupHandle_t s_scan_events;
static wifi_ap_record_t s_scan_records[CONFIG_WIFI_MGR_SCAN_MAX_AP];
#endif

static void status_lock(void) {
    if (s_status_mutex != NULL) {
        xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    }
}

static void status_unlock(void) {
    if (s_status_mutex != NULL) {
        xSemaphoreGive(s_status_mutex);
    }
}

static void set_state(wifi_mgr_state_t state) {
    status_lock();
    s_status.state = state;
    status_unlock();
}

static const char* wifi_mgr_mode_name(void) {
#if WIFI_MGR_HAS_STA && WIFI_MGR_HAS_AP
    return "APSTA";
#elif WIFI_MGR_HAS_AP
    return "AP";
#else
    return "STA";
#endif
}

static wifi_mode_t wifi_mgr_get_mode(void) {
#if WIFI_MGR_HAS_STA && WIFI_MGR_HAS_AP
    return WIFI_MODE_APSTA;
#elif WIFI_MGR_HAS_AP
    return WIFI_MODE_AP;
#else
    return WIFI_MODE_STA;
#endif
}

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
        case WIFI_MGR_STATE_AP_READY:
            return "AP_READY";
        case WIFI_MGR_STATE_STOPPED:
            return "STOPPED";
        case WIFI_MGR_STATE_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}

static void cancel_reconnect(void) {
    if (s_reconnect_timer != NULL) {
        esp_timer_stop(s_reconnect_timer);
    }
}

static void schedule_reconnect(uint32_t retry) {
    if (s_reconnect_timer == NULL) {
        return;
    }
    uint32_t delay = CONFIG_WIFI_MGR_RETRY_BASE_MS;
    for (uint32_t i = 1; i < retry && delay < CONFIG_WIFI_MGR_RETRY_MAX_MS; i++) {
        if (delay > CONFIG_WIFI_MGR_RETRY_MAX_MS / 2) {
            delay = CONFIG_WIFI_MGR_RETRY_MAX_MS;
            break;
        }
        delay *= 2;
    }
    if (delay > CONFIG_WIFI_MGR_RETRY_MAX_MS) {
        delay = CONFIG_WIFI_MGR_RETRY_MAX_MS;
    }
#if CONFIG_WIFI_MGR_RETRY_JITTER_PCT > 0
    int32_t span = (int32_t)(delay * CONFIG_WIFI_MGR_RETRY_JITTER_PCT / 100);
    if (span > 0) {
        int32_t offset = (int32_t)(esp_random() % (uint32_t)(2 * span + 1)) - span;
        int64_t d = (int64_t)delay + offset;
        if (d < 0) {
            d = 0;
        }
        delay = (uint32_t)d;
    }
#endif
    esp_timer_stop(s_reconnect_timer);
    esp_timer_start_once(s_reconnect_timer, (uint64_t)delay * 1000ULL);
    ESP_LOGI(TAG, "reconnect in %" PRIu32 " ms (retry=%" PRIu32 ")", delay, retry);
}

static void reconnect_timer_cb(void* arg) {
    (void)arg;
    if (!s_started || !s_sta_configured || !s_sta_auto_connect || s_sta_suspended) {
        return;
    }
    set_state(WIFI_MGR_STATE_CONNECTING);
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "reconnect failed: %s", esp_err_to_name(err));
    }
}

static void wifi_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg;
    (void)base;

    switch (id) {
        case WIFI_EVENT_STA_START: {
            bool connect = false;
            status_lock();
            if (s_sta_configured && s_sta_auto_connect && !s_sta_suspended) {
                s_status.state = WIFI_MGR_STATE_CONNECTING;
                connect = true;
            } else {
                s_status.state = WIFI_MGR_STATE_IDLE;
            }
            status_unlock();
            if (connect) {
                esp_wifi_connect();
            }
            break;
        }
        case WIFI_EVENT_STA_CONNECTED: {
            const wifi_event_sta_connected_t* ev = (const wifi_event_sta_connected_t*)data;
            char ssid[33] = {0};
            status_lock();
            s_sta_connected = true;
            s_status.sta_connected = true;
            s_status.sta_online = false;
            s_status.ip[0] = '\0';
            memset(s_status.ssid, 0, sizeof(s_status.ssid));
            if (ev != NULL) {
                size_t len = ev->ssid_len <= 32 ? ev->ssid_len : 32;
                memcpy(s_status.ssid, ev->ssid, len);
                memcpy(s_status.bssid, ev->bssid, sizeof(s_status.bssid));
                s_status.channel = ev->channel;
            }
            s_status.retry_count = 0;
            s_status.state = WIFI_MGR_STATE_CONNECTED;
            memcpy(ssid, s_status.ssid, sizeof(ssid));
            status_unlock();
            ESP_LOGI(TAG, "STA connected, ssid=%s", ssid);
            WIFI_MGR_URC("+WIFI: STATE=CONNECTED,SSID=\"%s\"", ssid);
            break;
        }
        case WIFI_EVENT_STA_DISCONNECTED: {
            const wifi_event_sta_disconnected_t* ev = (const wifi_event_sta_disconnected_t*)data;
            int reason = ev != NULL ? ev->reason : -1;
            bool reconnect = false;
            bool apply = false;
            uint32_t retry = 0;
            status_lock();
            s_sta_connected = false;
            s_status.sta_connected = false;
            s_status.sta_online = false;
            s_status.ip[0] = '\0';
            s_status.last_disconnect_reason = reason;
            s_status.retry_count++;
            retry = s_status.retry_count;
            if (s_apply_pending) {
                s_apply_pending = false;
                apply = true;
            }
            if (apply) {
                if (s_sta_auto_connect && !s_sta_suspended) {
                    s_status.state = WIFI_MGR_STATE_CONNECTING;
                } else {
                    s_status.state = WIFI_MGR_STATE_IDLE;
                }
            } else if (s_sta_configured && s_sta_auto_connect && !s_sta_suspended &&
                       (CONFIG_WIFI_MGR_MAX_RETRY == 0 || retry <= CONFIG_WIFI_MGR_MAX_RETRY)) {
                s_status.state = WIFI_MGR_STATE_RECONNECT_WAIT;
                reconnect = true;
            } else {
                s_status.state = WIFI_MGR_STATE_IDLE;
            }
            status_unlock();

            ESP_LOGW(TAG, "STA disconnected, reason=%d, retry=%" PRIu32, reason, retry);
            WIFI_MGR_URC("+WIFI: STATE=DISCONNECTED,REASON=%d,RETRY=%" PRIu32, reason, retry);
            if (apply) {
                if (s_sta_auto_connect && !s_sta_suspended) {
                    esp_wifi_connect();
                }
            } else if (reconnect) {
                schedule_reconnect(retry);
            }
            break;
        }
        case WIFI_EVENT_AP_START:
            status_lock();
            s_status.ap_started = true;
#if !WIFI_MGR_HAS_STA
            s_status.state = WIFI_MGR_STATE_AP_READY;
#endif
            status_unlock();
            ESP_LOGI(TAG, "AP started");
#if WIFI_MGR_HAS_AP
            WIFI_MGR_URC("+WIFI: AP_STARTED,SSID=\"%s\"", CONFIG_WIFI_MGR_AP_SSID);
#endif
            break;
        case WIFI_EVENT_AP_STOP:
            status_lock();
            s_status.ap_started = false;
            status_unlock();
            break;
        case WIFI_EVENT_AP_STACONNECTED:
            ESP_LOGI(TAG, "AP station connected");
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            ESP_LOGI(TAG, "AP station disconnected");
            break;
#if WIFI_MGR_HAS_STA
        case WIFI_EVENT_SCAN_DONE:
            if (s_scan_events != NULL) {
                xEventGroupSetBits(s_scan_events, WIFI_MGR_SCAN_DONE_BIT);
            }
            break;
#endif
        default:
            break;
    }
}

static void ip_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg;
    (void)base;

    if (id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t* ev = (const ip_event_got_ip_t*)data;
        char ip[16] = {0};
        char ssid[33] = {0};
        int8_t rssi = 0;
        esp_ip4addr_ntoa(&ev->ip_info.ip, ip, sizeof(ip));
#if WIFI_MGR_HAS_STA
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
        }
#endif
        status_lock();
        s_status.sta_online = true;
        s_status.state = WIFI_MGR_STATE_ONLINE;
        s_status.retry_count = 0;
        s_status.rssi = rssi;
        memcpy(s_status.ip, ip, sizeof(s_status.ip));
        memcpy(ssid, s_status.ssid, sizeof(ssid));
        status_unlock();
        ESP_LOGI(TAG, "STA got IP: %s", ip);
        WIFI_MGR_URC("+WIFI: STATE=ONLINE,SSID=\"%s\",IP=%s", ssid, ip);
    }
}

static void destroy_netifs(void) {
#if WIFI_MGR_HAS_STA
    if (s_sta_netif != NULL) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
    }
#endif
#if WIFI_MGR_HAS_AP
    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
#endif
}

#if WIFI_MGR_HAS_STA
static esp_err_t configure_sta(void) {
    app_cfg_wifi_t cfg;
    esp_err_t err = app_cfg_wifi_get(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "STA config unavailable: %s", esp_err_to_name(err));
        s_sta_configured = false;
        return ESP_OK;
    }
    if (cfg.ssid[0] == '\0') {
        ESP_LOGI(TAG, "STA not provisioned");
        s_sta_configured = false;
        return ESP_OK;
    }

    wifi_config_t wifi_cfg = {0};
    memcpy(wifi_cfg.sta.ssid, cfg.ssid, sizeof(wifi_cfg.sta.ssid));
    memcpy(wifi_cfg.sta.password, cfg.password, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = (cfg.password[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set STA config failed: %s", esp_err_to_name(err));
        return err;
    }
    s_sta_configured = true;
    s_sta_auto_connect = cfg.auto_connect;
    return ESP_OK;
}
#endif

#if WIFI_MGR_HAS_AP
static esp_err_t configure_ap(void) {
    const char* ssid = CONFIG_WIFI_MGR_AP_SSID;
    const char* password = CONFIG_WIFI_MGR_AP_PASSWORD;
    size_t ssid_len = strlen(ssid);
    size_t pass_len = strlen(password);

    if (ssid_len == 0 || ssid_len > 32) {
        ESP_LOGE(TAG, "invalid AP SSID length");
        return ESP_ERR_INVALID_ARG;
    }
    if (pass_len != 0 && (pass_len < 8 || pass_len > 63)) {
        ESP_LOGE(TAG, "invalid AP password length");
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t wifi_cfg = {0};
    memcpy(wifi_cfg.ap.ssid, ssid, ssid_len);
    wifi_cfg.ap.ssid_len = (uint8_t)ssid_len;
    memcpy(wifi_cfg.ap.password, password, pass_len);
    wifi_cfg.ap.channel = CONFIG_WIFI_MGR_AP_CHANNEL;
    wifi_cfg.ap.max_connection = CONFIG_WIFI_MGR_AP_MAX_CONN;
    wifi_cfg.ap.authmode = (pass_len != 0) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set AP config failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "AP configured: ssid=%s channel=%d", ssid, CONFIG_WIFI_MGR_AP_CHANNEL);
    return ESP_OK;
}
#endif

esp_err_t wifi_mgr_apply_config(void) {
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
#if WIFI_MGR_HAS_STA
    if (!s_started) {
        return ESP_OK;
    }
    cancel_reconnect();
    esp_err_t err = configure_sta();
    if (err != ESP_OK) {
        return err;
    }
    if (!s_sta_configured) {
        if (s_sta_connected) {
            (void)esp_wifi_disconnect();
        }
        set_state(WIFI_MGR_STATE_IDLE);
        return ESP_OK;
    }

    s_sta_suspended = false;
    status_lock();
    s_status.retry_count = 0;
    status_unlock();

    if (s_sta_connected) {
        s_apply_pending = true;
        err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            s_apply_pending = false;
            if (s_sta_auto_connect) {
                set_state(WIFI_MGR_STATE_CONNECTING);
                return esp_wifi_connect();
            }
        }
        return ESP_OK;
    }
    if (s_sta_auto_connect) {
        set_state(WIFI_MGR_STATE_CONNECTING);
        ESP_LOGI(TAG, "STA config applied, connecting");
        return esp_wifi_connect();
    }
    set_state(WIFI_MGR_STATE_IDLE);
    return ESP_OK;
#else
    return ESP_OK;
#endif
}

esp_err_t wifi_mgr_connect(void) {
    if (!s_inited || !s_started) {
        return ESP_ERR_INVALID_STATE;
    }
#if WIFI_MGR_HAS_STA
    cancel_reconnect();
    esp_err_t err = configure_sta();
    if (err != ESP_OK) {
        return err;
    }
    if (!s_sta_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    s_sta_suspended = false;
    status_lock();
    s_status.retry_count = 0;
    if (s_sta_connected) {
        s_status.state = WIFI_MGR_STATE_CONNECTED;
        status_unlock();
        return ESP_OK;
    }
    s_status.state = WIFI_MGR_STATE_CONNECTING;
    status_unlock();
    return esp_wifi_connect();
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t wifi_mgr_disconnect(void) {
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
#if WIFI_MGR_HAS_STA
    s_sta_suspended = true;
    cancel_reconnect();
    set_state(WIFI_MGR_STATE_IDLE);
    if (s_started) {
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_disconnect: %s", esp_err_to_name(err));
        }
    }
    return ESP_OK;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t wifi_mgr_get_status(wifi_mgr_status_t* out) {
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    status_lock();
    *out = s_status;
    status_unlock();
    return ESP_OK;
}

#if WIFI_MGR_HAS_STA
esp_err_t wifi_mgr_scan(wifi_mgr_ap_info_t* out, size_t max, size_t* count, uint32_t timeout_ms) {
    if (out == NULL || count == NULL || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!s_inited || !s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_scan_mutex == NULL || s_scan_events == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (timeout_ms == 0) {
        timeout_ms = CONFIG_WIFI_MGR_SCAN_TIMEOUT_MS;
    }
    if (xSemaphoreTake(s_scan_mutex, 0) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    xEventGroupClearBits(s_scan_events, WIFI_MGR_SCAN_DONE_BIT);
    wifi_scan_config_t cfg = {0};
    cfg.show_hidden = true;
    esp_err_t err = esp_wifi_scan_start(&cfg, false);
    if (err != ESP_OK) {
        xSemaphoreGive(s_scan_mutex);
        return err;
    }

    EventBits_t bits =
        xEventGroupWaitBits(s_scan_events, WIFI_MGR_SCAN_DONE_BIT, pdTRUE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if ((bits & WIFI_MGR_SCAN_DONE_BIT) == 0) {
        (void)esp_wifi_scan_stop();
        xSemaphoreGive(s_scan_mutex);
        return ESP_ERR_TIMEOUT;
    }

    uint16_t ap_num = 0;
    (void)esp_wifi_scan_get_ap_num(&ap_num);
    if (ap_num == 0) {
        (void)esp_wifi_clear_ap_list();
        xSemaphoreGive(s_scan_mutex);
        return ESP_OK;
    }

    uint16_t got = ap_num;
    if (got > CONFIG_WIFI_MGR_SCAN_MAX_AP) {
        got = CONFIG_WIFI_MGR_SCAN_MAX_AP;
    }
    err = esp_wifi_scan_get_ap_records(&got, s_scan_records);
    if (err != ESP_OK) {
        (void)esp_wifi_clear_ap_list();
        xSemaphoreGive(s_scan_mutex);
        return err;
    }

    size_t n = (got < max) ? got : max;
    for (size_t i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        size_t slen = 0;
        while (slen < 32 && s_scan_records[i].ssid[slen] != '\0') {
            slen++;
        }
        memcpy(out[i].ssid, s_scan_records[i].ssid, slen);
        out[i].rssi = s_scan_records[i].rssi;
        out[i].channel = s_scan_records[i].primary;
        out[i].authmode = (uint8_t)s_scan_records[i].authmode;
        memcpy(out[i].bssid, s_scan_records[i].bssid, sizeof(out[i].bssid));
    }
    *count = n;
    (void)esp_wifi_clear_ap_list();
    xSemaphoreGive(s_scan_mutex);
    return ESP_OK;
}
#else
esp_err_t wifi_mgr_scan(wifi_mgr_ap_info_t* out, size_t max, size_t* count, uint32_t timeout_ms) {
    (void)out;
    (void)max;
    (void)timeout_ms;
    if (count != NULL) {
        *count = 0;
    }
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

esp_err_t wifi_mgr_init(void) {
    if (s_inited) {
        return ESP_OK;
    }

    if (s_status_mutex == NULL) {
        s_status_mutex = xSemaphoreCreateMutex();
        if (s_status_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_reconnect_timer == NULL) {
        const esp_timer_create_args_t timer_args = {
            .callback = reconnect_timer_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "wifi_reconn",
        };
        esp_err_t err = esp_timer_create(&timer_args, &s_reconnect_timer);
        if (err != ESP_OK) {
            return err;
        }
    }
#if WIFI_MGR_HAS_STA
    if (s_scan_mutex == NULL) {
        s_scan_mutex = xSemaphoreCreateMutex();
        if (s_scan_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_scan_events == NULL) {
        s_scan_events = xEventGroupCreate();
        if (s_scan_events == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
#endif

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "netif init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "create event loop failed: %s", esp_err_to_name(err));
        return err;
    }

#if WIFI_MGR_HAS_STA
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        ESP_LOGE(TAG, "create STA netif failed");
        return ESP_ERR_NO_MEM;
    }
#endif
#if WIFI_MGR_HAS_AP
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_ap_netif == NULL) {
        ESP_LOGE(TAG, "create AP netif failed");
        err = ESP_ERR_NO_MEM;
        goto fail_netif;
    }
#endif

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        goto fail_netif;
    }

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set storage failed: %s", esp_err_to_name(err));
        goto fail_wifi;
    }

    err = esp_wifi_set_mode(wifi_mgr_get_mode());
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set mode failed: %s", esp_err_to_name(err));
        goto fail_wifi;
    }

    memset(&s_status, 0, sizeof(s_status));
#if WIFI_MGR_HAS_STA
    if (esp_wifi_get_mac(WIFI_IF_STA, s_status.mac) != ESP_OK) {
        memset(s_status.mac, 0, sizeof(s_status.mac));
    }
#else
    if (esp_wifi_get_mac(WIFI_IF_AP, s_status.mac) != ESP_OK) {
        memset(s_status.mac, 0, sizeof(s_status.mac));
    }
#endif

    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, &s_wifi_evt);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register WIFI_EVENT failed: %s", esp_err_to_name(err));
        goto fail_wifi;
    }

    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event_handler, NULL, &s_ip_evt);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register IP_EVENT failed: %s", esp_err_to_name(err));
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, s_wifi_evt);
        s_wifi_evt = NULL;
        goto fail_wifi;
    }

    s_status.state = WIFI_MGR_STATE_IDLE;
    s_inited = true;
#if CONFIG_ATCMD_ENABLE
    esp_err_t at_err = wifi_mgr_at_register();
    if (at_err != ESP_OK) {
        ESP_LOGW(TAG, "register AT commands failed: %s", esp_err_to_name(at_err));
    }
#endif
    ESP_LOGI(TAG, "initialized, mode=%s", wifi_mgr_mode_name());
    return ESP_OK;

fail_wifi:
    esp_wifi_deinit();
fail_netif:
    destroy_netifs();
    return err;
}

esp_err_t wifi_mgr_start(void) {
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_started) {
        return ESP_OK;
    }
    set_state(WIFI_MGR_STATE_STARTING);
    s_sta_suspended = false;

    esp_err_t err;
#if WIFI_MGR_HAS_STA
    err = configure_sta();
    if (err != ESP_OK) {
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
#endif
#if WIFI_MGR_HAS_AP
    err = configure_ap();
    if (err != ESP_OK) {
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
#endif

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        set_state(WIFI_MGR_STATE_ERROR);
        return err;
    }
    s_started = true;
    ESP_LOGI(TAG, "started, mode=%s", wifi_mgr_mode_name());
    return ESP_OK;
}

esp_err_t wifi_mgr_stop(void) {
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_started) {
        return ESP_OK;
    }

    cancel_reconnect();
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_stop failed: %s", esp_err_to_name(err));
        return err;
    }
    s_started = false;
    s_sta_connected = false;
    s_apply_pending = false;
    status_lock();
    s_status.sta_connected = false;
    s_status.sta_online = false;
    s_status.ap_started = false;
    s_status.ip[0] = '\0';
    s_status.state = WIFI_MGR_STATE_STOPPED;
    status_unlock();
    return ESP_OK;
}
