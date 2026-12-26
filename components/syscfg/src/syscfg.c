#include "syscfg/syscfg.h"
#include "syscfg_codec.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char* TAG = "syscfg";

#define SYSCFG_PARTITION_SUBTYPE 0x40

#define SLOT_A 0
#define SLOT_B 1

static const uint32_t s_slot_off[2] = {SYSCFG_SLOT_A_OFF, SYSCFG_SLOT_B_OFF};

typedef struct {
    bool valid;
    syscfg_header_t hdr;
    syscfg_wifi_t wifi;
    syscfg_system_t sys;
} slot_info_t;

static const esp_partition_t* s_part;
static bool s_ready;
static syscfg_state_t s_state = SYS_CFG_STATE_DEFAULTS;
static syscfg_wifi_t s_wifi;
static syscfg_system_t s_system;
static uint32_t s_seq;
static int s_slot = -1; /* 活动槽：0=A 1=B -1=无 */
static SemaphoreHandle_t s_lock;

/*---默认值---*/
static void cfg_set_defaults(void) {
    memset(&s_wifi, 0, sizeof(s_wifi));
    s_wifi.enabled = false;
    snprintf(s_wifi.country_code, sizeof(s_wifi.country_code), "%s", CONFIG_SYS_CFG_DEFAULT_COUNTRY);
    memset(&s_system, 0, sizeof(s_system));
    snprintf(s_system.hostname, sizeof(s_system.hostname), "%s", CONFIG_SYS_CFG_DEFAULT_HOSTNAME);
}
/*---槽位读取+校验---*/
static bool slot_is_blank(int idx) {
    uint8_t buf[64];
    for (uint32_t off = 0; off < SYSCFG_SLOT_SIZE; off += sizeof(buf)) {
        if (esp_partition_read(s_part, s_slot_off[idx] + off, buf, sizeof(buf)) != ESP_OK) {
            return false;
        }
        for (size_t i = 0; i < sizeof(buf); i++) {
            if (buf[i] != 0xFF) {
                return false;
            }
        }
    }
    return true;
}
/* 头部合法但 schema_ver 比本固件新 → 只读安全模式 */
static bool slot_schema_newer(int idx) {
    uint8_t raw[sizeof(syscfg_header_t)];
    syscfg_header_t h;

    if (esp_partition_read(s_part, s_slot_off[idx], raw, sizeof(raw)) != ESP_OK) {
        return false;
    }
    syscfg_codec_header_unpack(raw, sizeof(raw), &h);
    return h.magic == SYSCFG_MAGIC && h.magic_inv == ~SYSCFG_MAGIC && h.header_ver == SYSCFG_HEADER_VER &&
           h.schema_ver > SYSCFG_SCHEMA_VER;
}
/*从 Flash 的某个配置槽里读出一份系统配置，做完一系列合法性校验后，用out返回*/
static bool slot_load(int idx, slot_info_t* out) {
    uint8_t hdr_raw[sizeof(syscfg_header_t)];
    uint8_t payload[sizeof(syscfg_payload_v1_t)];
    syscfg_header_t hdr;

    memset(out, 0, sizeof(*out));
    if (esp_partition_read(s_part, s_slot_off[idx], hdr_raw, sizeof(hdr_raw)) != ESP_OK) {
        return false;
    }
    syscfg_codec_header_unpack(hdr_raw, sizeof(hdr_raw), &hdr);

    if (hdr.magic != SYSCFG_MAGIC || hdr.magic_inv != ~SYSCFG_MAGIC) {
        return false;
    }
    if (hdr.header_ver != SYSCFG_HEADER_VER) {
        ESP_LOGW(TAG, "slot %d:unsupported header_ver %u", idx, (unsigned)hdr.header_ver);
        return false;
    }
    if (hdr.payload_len != sizeof(syscfg_payload_v1_t)) {
        ESP_LOGW(TAG, "slot %d:bad payload_len %u", idx, (unsigned)hdr.payload_len);
        return false;
    }
    if (hdr.schema_ver > SYSCFG_SCHEMA_VER) {
        return false;
    }
    if (esp_partition_read(s_part, s_slot_off[idx] + sizeof(syscfg_header_t), payload, sizeof(payload)) != ESP_OK) {
        return false;
    }
    /*CRC覆盖*/
    uint32_t crc = esp_rom_crc32_le(0, hdr_raw, 24);
    crc = esp_rom_crc32_le(crc, payload, sizeof(payload));
    if (crc != hdr.crc32) {
        ESP_LOGW(TAG, "slot %d:crc mismatch", idx);
        return false;
    }

    syscfg_wifi_t w;
    syscfg_system_t sy;
    if (!syscfg_codec_payload_unpack(payload, sizeof(payload), &w, &sy)) {
        return false;
    }
    if (syscfg_validate_wifi(&w) != ESP_OK || syscfg_validate_system(&sy) != ESP_OK) {
        ESP_LOGW(TAG, "slot %d:field validation failed", idx);
        return false;
    }
    out->valid = true;
    out->hdr = hdr;
    out->wifi = w;
    out->sys = sy;

    return true;
}

/*---写入一条记录---*/
static esp_err_t record_write(int slot, const syscfg_wifi_t* w, const syscfg_system_t* sy, uint32_t seq) {
    uint8_t rec[sizeof(syscfg_header_t) + sizeof(syscfg_payload_v1_t)];
    syscfg_header_t hdr = {0};

    hdr.magic = SYSCFG_MAGIC;
    hdr.magic_inv = ~SYSCFG_MAGIC;
    hdr.header_ver = SYSCFG_HEADER_VER;
    hdr.schema_ver = SYSCFG_SCHEMA_VER;
    hdr.payload_len = sizeof(syscfg_payload_v1_t);
    hdr.seq = seq;
    hdr.flags = 0;

    syscfg_codec_header_pack(&hdr, rec);
    if (!syscfg_codec_payload_pack(w, sy, rec + sizeof(syscfg_header_t), sizeof(rec) - sizeof(syscfg_header_t))) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t crc = esp_rom_crc32_le(0, rec, 24);
    crc = esp_rom_crc32_le(crc, rec + sizeof(syscfg_header_t), hdr.payload_len);
    hdr.crc32 = crc;
    syscfg_codec_header_pack(&hdr, rec); /*把crc32填进头部*/

    uint32_t off = s_slot_off[slot];
    esp_err_t err = esp_partition_erase_range(s_part, off, SYSCFG_SLOT_SIZE);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_partition_write(s_part, off, rec, sizeof(rec));
    if (err != ESP_OK) {
        return err;
    }

#if CONFIG_SYS_CFG_VERIFY_READBACK
    uint8_t back[sizeof(rec)];
    err = esp_partition_read(s_part, off, back, sizeof(back));
    if (err != ESP_OK) {
        return err;
    }
    if (memcmp(back, rec, sizeof(rec)) != 0) {
        ESP_LOGE(TAG, "slot %d:readback mismatch", slot);
        return ESP_ERR_INVALID_STATE;
    }
#endif

    return ESP_OK;
}

/*---初始化---*/
esp_err_t syscfg_init(void) {
    if (s_ready) {
        return ESP_OK;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    cfg_set_defaults();
    /*在分区表里按类型/子类型/标签找 syscfg 分区*/
    s_part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, SYSCFG_PARTITION_SUBTYPE, CONFIG_SYS_CFG_PARTITION_LABEL);
    if (s_part == NULL) {
        ESP_LOGE(TAG, "partition '%s' not found", CONFIG_SYS_CFG_PARTITION_LABEL);
        s_state = SYS_CFG_STATE_DEFAULTS;
        s_ready = true;
        return ESP_ERR_NOT_FOUND;
    }
    if (slot_schema_newer(SLOT_A) || slot_schema_newer(SLOT_B)) {
        ESP_LOGW(TAG, "newer schema config found -> read-only mode");
        s_state = SYS_CFG_STATE_READ_ONLY;
        s_ready = true;
        return ESP_OK;
    }

    slot_info_t a, b;
    bool va = slot_load(SLOT_A, &a);
    bool vb = slot_load(SLOT_B, &b);

    if (va || vb) {
        const slot_info_t* pick;
        int pick_idx;
        if (va && vb) {
            if ((int32_t)(a.hdr.seq - b.hdr.seq) > 0) {
                pick = &a;
                pick_idx = SLOT_A;
            } else {
                pick = &b;
                pick_idx = SLOT_B;
            }
        } else if (va) {
            pick = &a;
            pick_idx = SLOT_A;
        } else {
            pick = &b;
            pick_idx = SLOT_B;
        }

        s_wifi = pick->wifi;
        s_system = pick->sys;
        s_seq = pick->hdr.seq;
        s_slot = pick_idx;
        s_state = SYS_CFG_STATE_NORMAL;
    } else {
        bool blank = slot_is_blank(SLOT_A) && slot_is_blank(SLOT_B);
        s_state = blank ? SYS_CFG_STATE_DEFAULTS : SYS_CFG_STATE_CORRUPT;
    }

    s_ready = true;
    ESP_LOGI(TAG, "init:state=%d seq=%u slot=%d", (int)s_state, (unsigned)s_seq, s_slot);
    return ESP_OK;
}

/*---查询---*/
bool syscfg_is_ready(void) { return s_ready; }
syscfg_state_t syscfg_get_state(void) { return s_state; }

esp_err_t syscfg_wifi_get(syscfg_wifi_t* out) {
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_wifi;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t syscfg_system_get(syscfg_system_t* out) {
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_system;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

/*---保存---*/
esp_err_t syscfg_wifi_set(const syscfg_wifi_t* cfg) {
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == SYS_CFG_STATE_READ_ONLY) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (syscfg_validate_wifi(cfg) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_slot >= 0 && memcmp(cfg, &s_wifi, sizeof(*cfg)) == 0)  // 对比新配置和当前内存中的 没变直接返回成功
    {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    uint32_t seq = s_seq + 1;
    int target = (s_slot == SLOT_A) ? SLOT_B : SLOT_A;

    // 新的wifi配置cfg+当前的system配置s_system+新seq打包成一条记录写入target槽
    esp_err_t err = record_write(target, cfg, &s_system, seq);
    if (err == ESP_OK) {
        s_wifi = *cfg;
        s_seq = seq;
        s_slot = target;
        s_state = SYS_CFG_STATE_NORMAL;
    }

    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t syscfg_system_set(const syscfg_system_t* cfg) {
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == SYS_CFG_STATE_READ_ONLY) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (syscfg_validate_system(cfg) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (memcmp(cfg, &s_system, sizeof(*cfg)) == 0) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    uint32_t seq = s_seq + 1;
    int target = (s_slot == SLOT_A) ? SLOT_B : SLOT_A;

    esp_err_t err = record_write(target, &s_wifi, cfg, seq);
    if (err == ESP_OK) {
        s_system = *cfg;
        s_seq = seq;
        s_slot = target;
        s_state = SYS_CFG_STATE_NORMAL;
    }

    xSemaphoreGive(s_lock);
    return err;
}
/*---恢复默认---*/
esp_err_t syscfg_reset_defaults(void) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == SYS_CFG_STATE_READ_ONLY) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    syscfg_wifi_t w = {0};
    syscfg_system_t sy = {0};
    w.enabled = false;
    snprintf(w.country_code, sizeof(w.country_code), "%s", CONFIG_SYS_CFG_DEFAULT_COUNTRY);
    snprintf(sy.hostname, sizeof(sy.hostname), "%s", CONFIG_SYS_CFG_DEFAULT_HOSTNAME);

    xSemaphoreTake(s_lock, portMAX_DELAY);

    uint32_t seq = s_seq + 1;
    int target = (s_slot == SLOT_A) ? SLOT_B : SLOT_A;

    esp_err_t err = record_write(target, &w, &sy, seq);
    if (err == ESP_OK) {
        s_wifi = w;
        s_system = sy;
        s_seq = seq;
        s_slot = target;
        s_state = SYS_CFG_STATE_NORMAL;
    }

    xSemaphoreGive(s_lock);
    return err;
}