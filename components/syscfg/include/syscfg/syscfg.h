/*对外*/
#pragma once 


#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C"{
#endif

/*---字段长度上限---*/
#define SYSCFG_SSID_MAX_LEN      32
#define SYSCFG_PASS_MAX_LEN     64
#define SYSCFG_HOSTNAME_MAX_LEN 32
/*---国家码：两位大写字母/数字加'\0'---*/
#define SYSCFG_COUNTRY_CODE_LEN  3

typedef enum{
	SYS_CFG_STATE_NORMAL = 0,/*成功加载有效配置*/
	SYS_CFG_STATE_DEFAULTS,/*两槽都空->用默认值*/
	SYS_CFG_STATE_CORRUPT,/*有坏槽但无可用记录->用默认值*/
	SYS_CFG_STATE_READ_ONLY,/*发现更高schema_ver->只读*/
}syscfg_state_t;

typedef struct{
	bool enabled;
	char ssid[33];/*1~32 字节*/
	char password[65];
	char country_code[3];
}syscfg_wifi_t;

typedef struct{
	char hostname[33];
}syscfg_system_t;

esp_err_t syscfg_init(void);
bool syscfg_is_ready(void);
syscfg_state_t syscfg_get_state(void);
esp_err_t syscfg_wifi_get(syscfg_wifi_t *out);
esp_err_t syscfg_wifi_set(const syscfg_wifi_t *cfg);
esp_err_t syscfg_system_get(syscfg_system_t *out);
esp_err_t syscfg_system_set(const syscfg_system_t *cfg);
esp_err_t syscfg_reset_defaults(void);

#ifdef __cplusplus

}
#endif

