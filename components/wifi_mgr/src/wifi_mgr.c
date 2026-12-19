#include "wifi_mgr/wifi_mgr.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char *TAG = "wifi_mgr";

ESP_EVENT_DEFINE_BASE(WIFI_MGR_EVENT);

static SemaphoreHandle_t s_lock;
static bool s_inited;
static wifi_mgr_state_t s_state = WIFI_MGR_STATE_UNINIT;
static wifi_mgr_status_t s_status;
static esp_netif_t *s_sta_netif;

/*---状态名---*/
const char *wifi_mgr_state_name(wifi_mgr_state_t state)
{
	switch(state){
		case WIFI_MGR_STATE_UNINIT:         return "UNINIT";
		case WIFI_MGR_STATE_IDLE:           return "IDLE";
		case WIFI_MGR_STATE_STARTING:       return "STARTING";
		case WIFI_MGR_STATE_CONNECTING:     return "CONNECTING";
		case WIFI_MGR_STATE_CONNECTED:      return "CONNECTED";
		case WIFI_MGR_STATE_ONLINE:         return "ONLINE";
		case WIFI_MGR_STATE_RECONNECT_WAIT: return "RECONNECT_WAIT";
		case WIFI_MGR_STATE_STOPPED:        return "STOPPED";
		case WIFI_MGR_STATE_ERROR:          return "ERROR";
		default:                            return "UNKNOWN";
	}
}
/*---状态切换 发事件---*/
static void set_state(wifi_mgr_state_t st)
{
	wifi_mgr_state_t old;

	xSemaphoreTake(s_lock,portMAX_DELAY);
	old = s_state;
	s_state=st;
	s_status.state=st;
	snprintf(s_status.state_name,sizeof(s_status.state_name),"%s",wifi_mgr_state_name(st));
	xSemaphoreGive(s_lock);

	if (old != st)
	{
		ESP_LOGI(TAG,"state:%s->%s",wifi_mgr_state_name(old),wifi_mgr_state_name(st));
		esp_event_post(WIFI_MGR_EVENT,WIFI_MGR_EVENT_STATE_CHANGED,&st,sizeof(st),
	                   portMAX_DELAY);
	}
}

/*---事件处理---*/
static void on_event(void *arg,esp_event_base_t base,int32_t id,void *data)
{
	(void)arg;
	if (base ==WIFI_EVENT)
	{
		if (id == WIFI_EVENT_STA_START)//STA启动
		{
			ESP_LOGI(TAG,"STA started -> connect");
			esp_wifi_connect();
			set_state(WIFI_MGR_STATE_CONNECTING);
		}else if (id == WIFI_EVENT_STA_CONNECTED)
		{
			const wifi_event_sta_connected_t *e = data;
			xSemaphoreTake(s_lock,portMAX_DELAY);
			memcpy(s_status.bssid,e->bssid,6);
			s_status.channel = e->channel;
			xSemaphoreGive(s_lock);
			set_state(WIFI_MGR_STATE_CONNECTED);
			esp_event_post(WIFI_MGR_EVENT,WIFI_MGR_EVENT_CONNECTED,NULL,0,portMAX_DELAY);
		}else if (id == WIFI_EVENT_STA_DISCONNECTED)
		{
			const wifi_event_sta_disconnected_t *e = data;
			xSemaphoreTake(s_lock,portMAX_DELAY);
			s_status.last_disconnect_reason=e->reason;
			xSemaphoreGive(s_lock);
			ESP_LOGW(TAG,"disconnected,reason=%d",(int)e->reason);
			set_state(WIFI_MGR_STATE_RECONNECT_WAIT);
			esp_event_post(WIFI_MGR_EVENT,WIFI_MGR_EVENT_DISCONNECTED,
				           &e->reason,sizeof(e->reason),portMAX_DELAY);
		}
	}else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
	{
		const ip_event_got_ip_t *e = data;
		xSemaphoreTake(s_lock,portMAX_DELAY);
		snprintf(s_status.ip,sizeof(s_status.ip),IPSTR,IP2STR(&e->ip_info.ip));
		snprintf(s_status.netmask,sizeof(s_status.netmask),IPSTR,IP2STR(&e->ip_info.netmask));
		snprintf(s_status.gateway,sizeof(s_status.gateway),IPSTR,IP2STR(&e->ip_info.gw));

		xSemaphoreGive(s_lock);
		set_state(WIFI_MGR_STATE_ONLINE);
		esp_event_post(WIFI_MGR_EVENT,WIFI_MGR_EVENT_GOT_IP,NULL,0,portMAX_DELAY);
	}	
}
/*---Init---*/
esp_err_t wifi_mgr_init(void)
{
	if (s_inited)
	{
		return ESP_OK;
	}
	if (s_lock == NULL)
	{
		s_lock = xSemaphoreCreateMutex();
		if (s_lock==NULL)
		{
			return ESP_ERR_NO_MEM;
		}
	}
	//初始化网络接口
	esp_err_t err = esp_netif_init();
	if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
	{
		ESP_LOGE(TAG,"esp_netif_init:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	//创建默认事件循环
	err = esp_event_loop_create_default();
	if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
	{
		ESP_LOGE(TAG,"esp_event_loop_create_default:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	//创建默认STA网络接口
	s_sta_netif = esp_netif_create_default_wifi_sta();
	if (s_sta_netif == NULL)
	{
		ESP_LOGE(TAG,"create default wifi sta netif failed");
		set_state(WIFI_MGR_STATE_ERROR);
		return ESP_ERR_NO_MEM;
	}
	//注册事件回调
	err = esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,on_event,NULL);
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"register WIFI_EVENT:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	
	err = esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,on_event,NULL);
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"register IP_EVENT:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	//初始化wifi驱动
	wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
	err = esp_wifi_init(&wcfg);
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"esp_wifi_init:%s(check C6 slave firmware / esp_hosted)",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	/*配置只信syscfg，不让wifi存NVS*/
	esp_wifi_set_storage(WIFI_STORAGE_RAM);
	esp_wifi_set_mode(WIFI_MODE_STA);

	//读取mac地址
	uint8_t mac[6];
	if (esp_wifi_get_mac(WIFI_IF_STA,mac) == ESP_OK)
	{
		xSemaphoreTake(s_lock,portMAX_DELAY);
		memcpy(s_status.sta_mac,mac,6);
		xSemaphoreGive(s_lock);
	}
	
	s_inited = true;
	set_state(WIFI_MGR_STATE_IDLE);
	ESP_LOGI(TAG,"initialized");
	return ESP_OK;
}
/*--statrt---*/
esp_err_t wifi_mgr_start(void)
{
	if (!s_inited)
	{
		return ESP_ERR_INVALID_STATE;
	}
	
	syscfg_wifi_t cfg;
	esp_err_t err = syscfg_wifi_get(&cfg);
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"syscfg_wifi_get:%s",esp_err_to_name(err));
		return err;
	}
	
	xSemaphoreTake(s_lock,portMAX_DELAY);
	s_status.enabled = cfg.enabled;
	s_status.provisioned = (cfg.ssid[0] != '\0');
	snprintf(s_status.ssid,sizeof(s_status.ssid),"%s",cfg.ssid);
	xSemaphoreGive(s_lock);

	if (!cfg.enabled || cfg.ssid[0] == '\0')
	{
		ESP_LOGI(TAG,"no config / disabled -> IDLE");
		set_state(WIFI_MGR_STATE_IDLE);
		return ESP_OK;
	}

	set_state(WIFI_MGR_STATE_STARTING);

	wifi_config_t wc = {0};
	memcpy(wc.sta.ssid,cfg.ssid,sizeof(wc.sta.ssid));
	memcpy(wc.sta.password,cfg.password,sizeof(wc.sta.password));
	wc.sta.threshold.authmode = (cfg.password[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

	err = esp_wifi_set_config(WIFI_IF_STA,&wc);
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"esp_wifi_set_config:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	
	err = esp_wifi_start();
	if (err != ESP_OK)
	{
		ESP_LOGE(TAG,"esp_wifi_start:%s",esp_err_to_name(err));
		set_state(WIFI_MGR_STATE_ERROR);
		return err;
	}
	
	return ESP_OK;
}
/*---status---*/
esp_err_t wifi_mgr_get_status(wifi_mgr_status_t *out)
{
	if (out == NULL)
	{
		return ESP_ERR_INVALID_ARG;
	}
	if (s_lock == NULL)
	{
		return ESP_ERR_INVALID_ARG;
	}
	xSemaphoreTake(s_lock,portMAX_DELAY);
	*out = s_status;
	xSemaphoreGive(s_lock);
	return ESP_OK;
}
