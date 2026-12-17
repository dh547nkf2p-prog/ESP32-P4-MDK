#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_cfg/app_cfg.h"

#define APP_CFG_SLOT_SIZE 4096
#define APP_CFG_HEADER_SIZE 32
#define APP_CFG_HEADER_CRC_LEN 28
#define APP_CFG_PAYLOAD_SIZE 104
#define APP_CFG_RECORD_SIZE (APP_CFG_HEADER_SIZE + APP_CFG_PAYLOAD_SIZE)

#define APP_CFG_HEADER_VERSION 1
#define APP_CFG_SCHEMA_VERSION 1

typedef struct {
    uint16_t header_ver;
    uint16_t schema_ver;
    uint32_t payload_len;
    uint32_t seq;
    uint32_t flags;
    uint32_t reserved;
    uint32_t crc32;
} app_cfg_record_header_t;

typedef enum {
    APP_CFG_SLOT_EMPTY = 0,
    APP_CFG_SLOT_VALID,
    APP_CFG_SLOT_FUTURE,
    APP_CFG_SLOT_CORRUPT,
} app_cfg_slot_status_t;

void app_cfg_codec_defaults(app_cfg_wifi_t* out);
bool app_cfg_codec_seq_newer(uint32_t a, uint32_t b);
app_cfg_slot_status_t app_cfg_codec_inspect_header(const uint8_t header[APP_CFG_HEADER_SIZE],
                                                   app_cfg_record_header_t* out);
app_cfg_slot_status_t app_cfg_codec_decode_payload(const uint8_t header[APP_CFG_HEADER_SIZE],
                                                   const app_cfg_record_header_t* hdr, const uint8_t* payload,
                                                   size_t payload_size, app_cfg_wifi_t* out);
esp_err_t app_cfg_codec_encode(const app_cfg_wifi_t* wifi, uint32_t seq, uint8_t record[APP_CFG_RECORD_SIZE]);
uint32_t app_cfg_codec_calc_crc(const uint8_t header[APP_CFG_HEADER_SIZE], const uint8_t* payload, size_t payload_len);
app_cfg_validate_result_t app_cfg_codec_validate_wifi(const app_cfg_wifi_t* cfg);
