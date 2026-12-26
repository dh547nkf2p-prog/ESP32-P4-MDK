#include "syscfg_codec.h"

#include <ctype.h>
#include <string.h>

#include "esp_rom_crc.h"

/*---小端读写---*/
static void put_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t get_u16(const uint8_t* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

static uint32_t get_u32(const uint8_t* p) {
    return (uint32_t)(p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

/*---CRC32---*/
uint32_t syscfg_codec_crc32(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) {
        return 0;
    }
    return esp_rom_crc32_le(0, data, (uint32_t)len);
}

/*---头部28B---*/
void syscfg_codec_header_pack(const syscfg_header_t* hdr, uint8_t* out) {
    put_u32(out + 0, hdr->magic);
    put_u32(out + 4, hdr->magic_inv);
    put_u16(out + 8, hdr->header_ver);
    put_u16(out + 10, hdr->schema_ver);
    put_u32(out + 12, hdr->payload_len);
    put_u32(out + 16, hdr->seq);
    put_u32(out + 20, hdr->flags);
    put_u32(out + 24, hdr->crc32);
}
void syscfg_codec_header_unpack(const uint8_t* raw, size_t len, syscfg_header_t* out) {
    if (len < sizeof(syscfg_header_t)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    out->magic = get_u32(raw + 0);
    out->magic_inv = get_u32(raw + 4);
    out->header_ver = get_u16(raw + 8);
    out->schema_ver = get_u16(raw + 10);
    out->payload_len = get_u32(raw + 12);
    out->seq = get_u32(raw + 16);
    out->flags = get_u32(raw + 20);
    out->crc32 = get_u32(raw + 24);
}
/*---payload v1 (136B)---*/
bool syscfg_codec_payload_pack(const syscfg_wifi_t* wifi, const syscfg_system_t* sys, uint8_t* out, size_t cap) {
    if (wifi == nullptr || sys == nullptr || out == nullptr || cap < sizeof(syscfg_payload_v1_t)) {
        return false;
    }

    syscfg_payload_v1_t p = {0};
    p.enabled = wifi->enabled ? 1 : 0;
    memcpy(p.ssid, wifi->ssid, sizeof(p.ssid));
    memcpy(p.password, wifi->password, sizeof(p.password));
    memcpy(p.country_code, wifi->country_code, sizeof(p.country_code));
    memcpy(p.hostname, sys->hostname, sizeof(p.hostname));

    memcpy(out, &p, sizeof(p));
    return true;
}

bool syscfg_codec_payload_unpack(const uint8_t* raw, size_t len, syscfg_wifi_t* wifi, syscfg_system_t* sys) {
    if (raw == nullptr || wifi == nullptr || sys == nullptr || len != sizeof(syscfg_payload_v1_t)) {
        return false;
    }
    syscfg_payload_v1_t p;
    memcpy(&p, raw, sizeof(p));

    memset(wifi, 0, sizeof(*wifi));
    memset(sys, 0, sizeof(*sys));

    wifi->enabled = (p.enabled != 0);
    memcpy(wifi->ssid, p.ssid, sizeof(wifi->ssid));
    memcpy(wifi->password, p.password, sizeof(wifi->password));
    memcpy(wifi->country_code, p.country_code, sizeof(wifi->country_code));
    memcpy(sys->hostname, p.hostname, sizeof(sys->hostname));

    /* 强制截断盘上数据 */
    wifi->ssid[sizeof(wifi->ssid) - 1] = '\0';
    wifi->password[sizeof(wifi->password) - 1] = '\0';
    wifi->country_code[sizeof(wifi->country_code) - 1] = '\0';
    sys->hostname[sizeof(sys->hostname) - 1] = '\0';

    return true;
}

/*---字段级校验---*/

/***只保留可见、正常可打印的 ASCII，去掉控制符***/
static bool ssid_char_ok(char c) {
    unsigned char u = (unsigned char)c;
    return u >= 0x20 && u != 0x7F;
}

esp_err_t syscfg_validate_wifi(const syscfg_wifi_t* cfg) {
    if (cfg == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    /* SSID：必须 '\0' 结尾，0~32 字节，无控制字符；enabled 时必须非空 */
    size_t n = strnlen(cfg->ssid, sizeof(cfg->ssid));  // 安全版求字符串长度
    if (n == sizeof(cfg->ssid) || n > SYSCFG_SSID_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        if (!ssid_char_ok(cfg->ssid[i])) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (cfg->enabled && n == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 密码：空或 8~63 字节，或 64 位十六进制 */
    size_t pn = strnlen(cfg->password, sizeof(cfg->password));
    if (pn == sizeof(cfg->password)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pn != 0 && !(pn >= 8 && pn <= 63)) {
        if (pn != 64) {
            return ESP_ERR_INVALID_ARG;
        }
        for (size_t i = 0; i < 64; i++) {
            if (!isxdigit((unsigned char)cfg->password[i]))  // 判断字符是不是十六进制字符
            {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }

    /*国家码：2位大写字母/数字*/
    if (strnlen(cfg->country_code, sizeof(cfg->country_code)) != 2) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < 2; i++) {
        char c = cfg->country_code[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
            return ESP_ERR_INVALID_ARG;
        }
    }

    return ESP_OK;
}
esp_err_t syscfg_validate_system(const syscfg_system_t* cfg) {
    if (cfg == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t n = strnlen(cfg->hostname, sizeof(cfg->hostname));
    if (n == 0 || n > SYSCFG_HOSTNAME_MAX_LEN || n == sizeof(cfg->hostname)) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        char c = cfg->hostname[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_OK;
}
