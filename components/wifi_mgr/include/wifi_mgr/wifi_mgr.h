#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_event.h"

#include "syscfg/syscfg.h"

#ifdef __cplusplus
extern "C"{
#endif

typedef enum{
	WIFI_MGR_STATE_UNINIT =0,
	WIFI_MGR_STATE_IDLE,
	WIFI_MGR_STATE_STARTING,
	WIFI_MGR_STATE_CONNECTING,
	WIFI_MGR_STATE_CONNECTED,
	WIFI_MGR_STATE_ONLINE,
	WIFI_MGR_STATE_RECONNECT_WAIT,
	WIFI_MGR_STATE_STOPPED,
	WIFI_MGR_STATE_ERROR,
}wifi_mgr_state_t;

/*事件基*/
ESP_EVENT_DECLARE_BASE(WIFI_MGR_EVENT);

typedef enum{
	WIFI_MGR_EVENT_STATE_CHANGED = 0,
	WIFI_MGR_EVENT_CONNECTED,
	WIFI_MGR_EVENT_GOT_IP,
	WIFI_MGR_EVENT_DISCONNECTED,
	WIFI_MGR_EVENT_SCAN_DONE,
	WIFI_MGR_EVENT_CONFIG_CHANGED,
}wifi_mgr_event_t;

typedef struct{
	char    ssid[33];
	uint8_t bssid[6];
	uint8_t channel;
	int8_t  rssi;
	uint8_t auth;/* wifi_auth_mode_t 的数值，避免在头里引 esp_wifi.h */
}wifi_mgr_ap_info_t;

typedef struct 
{
	wifi_mgr_state_t state;
	char         state_name[16];

	char         ssid[33];
	uint8_t      bssid[6];
	uint8_t      channel;
	int8_t       rssi;

	char         ip[16];
	char         netmask[16];
	char         gateway[16];
	char         dns[16];

	uint8_t      sta_mac[6];
	uint16_t     last_disconnect_reason;
	uint32_t     retry_count;
	int64_t      connected_since_ms;

	bool         enabled;
	bool         provisioned;
	bool         hosted_ready;
	char         hosted_ver[32];
}wifi_mgr_status_t;

esp_err_t wifi_mgr_init(void);
esp_err_t wifi_mgr_start(void);
esp_err_t wifi_mgr_stop(void);

esp_err_t wifi_mgr_apply_config(const syscfg_wifi_t *cfg);
esp_err_t wifi_mgr_connect(void);
esp_err_t wifi_mgr_disconnect(bool suspend_auto);

esp_err_t wifi_mgr_scan(uint32_t timeout_ms,wifi_mgr_ap_info_t *out,
                        size_t max,size_t *count);
esp_err_t wifi_mgr_get_status(wifi_mgr_status_t *out);

const char *wifi_mgr_state_name(wifi_mgr_state_t state);

#ifdef __cplusplus

}
#endif