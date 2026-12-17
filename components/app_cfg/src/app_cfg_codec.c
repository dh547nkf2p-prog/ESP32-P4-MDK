#include "app_cfg_priv.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_crc.h"

#define APP_CFG_MAGIC 0x47464341u /* 小端字节序为 ASCII "ACFG" */

#define HDR_OFF_MAGIC 0
#define HDR_OFF_MAGIC_INV 4
#define HDR_OFF_HEADER_VER 8
#define HDR_OFF_SCHEMA_VER 10
#define HDR_OFF_PAYLOAD_LEN 12
#define HDR_OFF_SEQ 16
#define HDR_OFF_FLAGS 20
#define HDR_OFF_RESERVED 24
#define HDR_OFF_CRC32 28

#define PAY_OFF_AUTO_CONNECT 0
#define PAY_OFF_SSID 1
#define PAY_OFF_PASSWORD (PAY_OFF_SSID + APP_CFG_SSID_MAX_LEN + 1)
#define PAY_OFF_RESERVED (PAY_OFF_PASSWORD + APP_CFG_PASSWORD_MAX_LEN + 1)

_Static_assert(PAY_OFF_RESERVED == 99, "unexpected payload layout");
_Static_assert(APP_CFG_PAYLOAD_SIZE == 104, "unexpected payload size");
_Static_assert(APP_CFG_HEADER_CRC_LEN == HDR_OFF_CRC32, "header CRC layout mismatch");

static void put_le16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_le16(const uint8_t* p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }

static uint32_t get_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool is_erased(const uint8_t* buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

static bool string_is_terminated(const char* s, size_t cap) { return (s != NULL) && (memchr(s, '\0', cap) != NULL); }

static bool is_hex_char(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

static bool copy_field_canonical(char* dst, size_t dst_cap, const uint8_t* src, size_t src_len) {
    if (dst == NULL || src == NULL || dst_cap != src_len) {
        return false;
    }
    const uint8_t* nul = (const uint8_t*)memchr(src, '\0', src_len);
    if (nul == NULL) {
        return false;
    }
    memset(dst, 0, dst_cap);
    size_t copy_len = (size_t)(nul - src);
    if (copy_len > 0) {
        memcpy(dst, src, copy_len);
    }
    return true;
}

static void encode_string_field(uint8_t* dst, size_t dst_len, const char* src) {
    memset(dst, 0, dst_len);
    size_t len = strlen(src);
    if (len > dst_len - 1) {
        len = dst_len - 1;
    }
    memcpy(dst, src, len);
}

app_cfg_validate_result_t app_cfg_codec_validate_wifi(const app_cfg_wifi_t* cfg) {
    if (cfg == NULL) {
        return APP_CFG_VALIDATE_INVALID_ARG;
    }
    if (!string_is_terminated(cfg->ssid, sizeof(cfg->ssid)) ||
        !string_is_terminated(cfg->password, sizeof(cfg->password))) {
        return APP_CFG_VALIDATE_INVALID_ARG;
    }

    size_t ssid_len = strlen(cfg->ssid);
    if (ssid_len > APP_CFG_SSID_MAX_LEN) {
        return APP_CFG_VALIDATE_INVALID_SSID;
    }
    for (const unsigned char* p = (const unsigned char*)cfg->ssid; *p != '\0'; p++) {
        if (*p < 0x20 || *p == 0x7F) {
            return APP_CFG_VALIDATE_INVALID_SSID;
        }
    }

    size_t pass_len = strlen(cfg->password);
    if (ssid_len == 0 && pass_len != 0) {
        return APP_CFG_VALIDATE_INVALID_COMBINATION;
    }
    if (pass_len != 0) {
        if (pass_len >= 8 && pass_len <= 63) {
            for (const unsigned char* p = (const unsigned char*)cfg->password; *p != '\0'; p++) {
                if (*p < 0x20 || *p > 0x7E) {
                    return APP_CFG_VALIDATE_INVALID_PASSWORD;
                }
            }
        } else if (pass_len == 64) {
            for (size_t i = 0; i < pass_len; i++) {
                if (!is_hex_char(cfg->password[i])) {
                    return APP_CFG_VALIDATE_INVALID_PASSWORD;
                }
            }
        } else {
            return APP_CFG_VALIDATE_INVALID_PASSWORD;
        }
    }
    return APP_CFG_VALIDATE_OK;
}

bool app_cfg_codec_seq_newer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

uint32_t app_cfg_codec_calc_crc(const uint8_t header[APP_CFG_HEADER_SIZE], const uint8_t* payload, size_t payload_len) {
    uint32_t crc = esp_crc32_le(0, header, APP_CFG_HEADER_CRC_LEN);
    crc = esp_crc32_le(crc, payload, (uint32_t)payload_len);
    return crc;
}

app_cfg_slot_status_t app_cfg_codec_inspect_header(const uint8_t header[APP_CFG_HEADER_SIZE],
                                                   app_cfg_record_header_t* out) {
    if (header == NULL || out == NULL) {
        return APP_CFG_SLOT_CORRUPT;
    }
    if (is_erased(header, APP_CFG_HEADER_SIZE)) {
        return APP_CFG_SLOT_EMPTY;
    }

    uint32_t magic = get_le32(header + HDR_OFF_MAGIC);
    uint32_t magic_inv = get_le32(header + HDR_OFF_MAGIC_INV);
    if (magic != APP_CFG_MAGIC || magic_inv != ~APP_CFG_MAGIC) {
        return APP_CFG_SLOT_CORRUPT;
    }

    uint16_t header_ver = get_le16(header + HDR_OFF_HEADER_VER);
    if (header_ver > APP_CFG_HEADER_VERSION) {
        return APP_CFG_SLOT_FUTURE;
    }
    if (header_ver != APP_CFG_HEADER_VERSION) {
        return APP_CFG_SLOT_CORRUPT;
    }

    uint32_t payload_len = get_le32(header + HDR_OFF_PAYLOAD_LEN);
    if (payload_len == 0 || payload_len > (APP_CFG_SLOT_SIZE - APP_CFG_HEADER_SIZE)) {
        return APP_CFG_SLOT_CORRUPT;
    }

    uint16_t schema_ver = get_le16(header + HDR_OFF_SCHEMA_VER);
    if (schema_ver > APP_CFG_SCHEMA_VERSION) {
        return APP_CFG_SLOT_FUTURE;
    }
    if (schema_ver == 0) {
        return APP_CFG_SLOT_CORRUPT;
    }
    if (payload_len != APP_CFG_PAYLOAD_SIZE) {
        return APP_CFG_SLOT_CORRUPT;
    }

    out->header_ver = header_ver;
    out->schema_ver = schema_ver;
    out->payload_len = payload_len;
    out->seq = get_le32(header + HDR_OFF_SEQ);
    out->flags = get_le32(header + HDR_OFF_FLAGS);
    out->reserved = get_le32(header + HDR_OFF_RESERVED);
    out->crc32 = get_le32(header + HDR_OFF_CRC32);
    return APP_CFG_SLOT_VALID;
}

app_cfg_slot_status_t app_cfg_codec_decode_payload(const uint8_t header[APP_CFG_HEADER_SIZE],
                                                   const app_cfg_record_header_t* hdr, const uint8_t* payload,
                                                   size_t payload_size, app_cfg_wifi_t* out) {
    if (header == NULL || hdr == NULL || payload == NULL || out == NULL) {
        return APP_CFG_SLOT_CORRUPT;
    }
    if (hdr->header_ver != APP_CFG_HEADER_VERSION || hdr->schema_ver != APP_CFG_SCHEMA_VERSION) {
        return APP_CFG_SLOT_CORRUPT;
    }
    if (hdr->payload_len != APP_CFG_PAYLOAD_SIZE || payload_size < hdr->payload_len) {
        return APP_CFG_SLOT_CORRUPT;
    }

    uint32_t crc = app_cfg_codec_calc_crc(header, payload, hdr->payload_len);
    if (crc != hdr->crc32) {
        return APP_CFG_SLOT_CORRUPT;
    }
    if (hdr->flags != 0) {
        return APP_CFG_SLOT_FUTURE;
    }

    app_cfg_wifi_t tmp;
    memset(&tmp, 0, sizeof(tmp));

    uint8_t auto_connect = payload[PAY_OFF_AUTO_CONNECT];
    if (auto_connect > 1) {
        return APP_CFG_SLOT_CORRUPT;
    }
    tmp.auto_connect = (auto_connect != 0);

    if (!copy_field_canonical(tmp.ssid, sizeof(tmp.ssid), payload + PAY_OFF_SSID, APP_CFG_SSID_MAX_LEN + 1) ||
        !copy_field_canonical(tmp.password, sizeof(tmp.password), payload + PAY_OFF_PASSWORD,
                              APP_CFG_PASSWORD_MAX_LEN + 1)) {
        return APP_CFG_SLOT_CORRUPT;
    }

    if (app_cfg_codec_validate_wifi(&tmp) != APP_CFG_VALIDATE_OK) {
        return APP_CFG_SLOT_CORRUPT;
    }

    *out = tmp;
    return APP_CFG_SLOT_VALID;
}

esp_err_t app_cfg_codec_encode(const app_cfg_wifi_t* wifi, uint32_t seq, uint8_t record[APP_CFG_RECORD_SIZE]) {
    if (wifi == NULL || record == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (app_cfg_codec_validate_wifi(wifi) != APP_CFG_VALIDATE_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(record, 0, APP_CFG_RECORD_SIZE);
    put_le32(record + HDR_OFF_MAGIC, APP_CFG_MAGIC);
    put_le32(record + HDR_OFF_MAGIC_INV, ~APP_CFG_MAGIC);
    put_le16(record + HDR_OFF_HEADER_VER, APP_CFG_HEADER_VERSION);
    put_le16(record + HDR_OFF_SCHEMA_VER, APP_CFG_SCHEMA_VERSION);
    put_le32(record + HDR_OFF_PAYLOAD_LEN, APP_CFG_PAYLOAD_SIZE);
    put_le32(record + HDR_OFF_SEQ, seq);
    put_le32(record + HDR_OFF_FLAGS, 0);
    put_le32(record + HDR_OFF_RESERVED, 0);

    uint8_t* payload = record + APP_CFG_HEADER_SIZE;
    payload[PAY_OFF_AUTO_CONNECT] = wifi->auto_connect ? 1u : 0u;
    encode_string_field(payload + PAY_OFF_SSID, APP_CFG_SSID_MAX_LEN + 1, wifi->ssid);
    encode_string_field(payload + PAY_OFF_PASSWORD, APP_CFG_PASSWORD_MAX_LEN + 1, wifi->password);

    uint32_t crc = app_cfg_codec_calc_crc(record, payload, APP_CFG_PAYLOAD_SIZE);
    put_le32(record + HDR_OFF_CRC32, crc);
    return ESP_OK;
}

void app_cfg_codec_defaults(app_cfg_wifi_t* out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->auto_connect = true;
}
