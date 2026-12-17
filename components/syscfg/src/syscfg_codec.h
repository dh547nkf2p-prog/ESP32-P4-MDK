/*syscfg私有接口：盘上记录格式+编解码*/
#pragma once 


#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "syscfg/syscfg.h"

#ifdef __cplusplus
extern "C" {
#endif

/*盘上格式常量*/
#define SYSCFG_MAGIC       0x47464353u
#define SYSCFG_HEADER_VER  1
#define SYSCFG_SCHEMA_VER  1

#define SYSCFG_SLOT_SIZE   0x1000
#define SYSCFG_SLOT_A_OFF  0x0000
#define SYSCFG_SLOT_B_OFF  0x1000

/*---记录头：28字节---*/
typedef struct{
	uint32_t magic;
	uint32_t magic_inv;
	uint16_t header_ver;
	uint16_t schema_ver;
	uint32_t payload_len;
	uint32_t seq;
	uint32_t flags;
	uint32_t crc32;
}syscfg_header_t;

_Static_assert(sizeof(syscfg_header_t) == 28,"syscfg_header_t must be 28 bytes");

/*---payload v1:13}6字节 无隐式padding---*/
typedef struct{
	uint8_t enabled;                               /*+0*/
	char    ssid[SYSCFG_SSID_MAX_LEN + 1];         /*+1*/
	char    password[SYSCFG_PASS_MAX_LEN + 1];      /*+34*/
	char    country_code[SYSCFG_COUNTRY_CODE_LEN]; /*+99*/
	char    hostname[SYSCFG_HOSTNAME_MAX_LEN + 1]; /*+102*/
	uint8_t reserved[1];                           /*+135写0*/
}syscfg_payload_v1_t;

_Static_assert(sizeof(syscfg_payload_v1_t) == 136,"syscfg_payload_v1_t must be 136 bytes");

/*---编解码（纯函数，无全局状态---*/
/*CRC32*/
uint32_t syscfg_codec_crc32(const uint8_t *data,size_t len);

/*头部结构*/
void syscfg_codec_header_pack(const syscfg_header_t *hdr,uint8_t *out);
void syscfg_codec_header_unpack(const uint8_t *raw,size_t len,syscfg_header_t *out);

/*payload v1:内存结构*/
bool syscfg_codec_payload_pack(const syscfg_wifi_t *wifi,const syscfg_system_t *sys,
	                           uint8_t *out,size_t cap);
bool syscfg_codec_payload_unpack(const uint8_t *raw,size_t len,
	                           syscfg_wifi_t *wifi,syscfg_system_t *sys);							   

/*字段级校验；非法返回ESP_ERR_INVALID_ARG*/
esp_err_t syscfg_validate_wifi(const syscfg_wifi_t *cfg);
esp_err_t syscfg_validate_system(const syscfg_system_t *cfg);

#ifdef __cplusplus
}
#endif
