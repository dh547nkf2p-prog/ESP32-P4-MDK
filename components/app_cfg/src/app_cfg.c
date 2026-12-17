#include "app_cfg/app_cfg.h"
#include "app_cfg_priv.h"

#include <inttypes.h>
#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#define APP_CFG_PARTITION_SUBTYPE ((esp_partition_subtype_t)0x40)

static const char* TAG = "app_cfg";

typedef struct {
    app_cfg_slot_status_t status;
    uint32_t seq;
    app_cfg_wifi_t wifi;
} app_cfg_slot_info_t;

static SemaphoreHandle_t s_mutex;
static bool s_inited;
static app_cfg_state_t s_state = APP_CFG_STATE_DEFAULTS;
static bool s_read_only;
static const esp_partition_t* s_partition;
static int s_active_slot = -1;
static uint32_t s_active_seq = 1;
static app_cfg_wifi_t s_wifi;

static size_t slot_offset(int slot) { return (size_t)slot * APP_CFG_SLOT_SIZE; }

static esp_err_t app_cfg_lock(void) {
    if (s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return (xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

static void app_cfg_unlock(void) { xSemaphoreGive(s_mutex); }

static bool wifi_equal(const app_cfg_wifi_t* a, const app_cfg_wifi_t* b) {
    return a->auto_connect == b->auto_connect && strcmp(a->ssid, b->ssid) == 0 && strcmp(a->password, b->password) == 0;
}

static void load_slot(int slot, app_cfg_slot_info_t* info) {
    memset(info, 0, sizeof(*info));
    info->status = APP_CFG_SLOT_CORRUPT;

    const size_t offset = slot_offset(slot);
    uint8_t header[APP_CFG_HEADER_SIZE] __attribute__((aligned(4)));
    uint8_t payload[APP_CFG_PAYLOAD_SIZE] __attribute__((aligned(4)));

    esp_err_t err = esp_partition_read(s_partition, offset, header, sizeof(header));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "read slot %d header failed: %s", slot, esp_err_to_name(err));
        return;
    }

    app_cfg_record_header_t hdr;
    info->status = app_cfg_codec_inspect_header(header, &hdr);
    if (info->status != APP_CFG_SLOT_VALID) {
        return;
    }

    err = esp_partition_read(s_partition, offset + APP_CFG_HEADER_SIZE, payload, hdr.payload_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "read slot %d payload failed: %s", slot, esp_err_to_name(err));
        info->status = APP_CFG_SLOT_CORRUPT;
        return;
    }

    info->status = app_cfg_codec_decode_payload(header, &hdr, payload, sizeof(payload), &info->wifi);
    if (info->status == APP_CFG_SLOT_VALID) {
        info->seq = hdr.seq;
    }
}

static esp_err_t commit_locked(const app_cfg_wifi_t* wifi) {
    if (s_partition == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_read_only) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (app_cfg_codec_validate_wifi(wifi) != APP_CFG_VALIDATE_OK) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_active_slot >= 0 && wifi_equal(&s_wifi, wifi)) {
        return ESP_OK;
    }

    const int target_slot = (s_active_slot == 0) ? 1 : 0;
    const uint32_t seq = (s_active_slot >= 0) ? (s_active_seq + 1u) : 1u;
    const size_t offset = slot_offset(target_slot);

    uint8_t record[APP_CFG_RECORD_SIZE] __attribute__((aligned(4)));
    esp_err_t err = app_cfg_codec_encode(wifi, seq, record);
    if (err != ESP_OK) {
        return err;
    }

    err = esp_partition_erase_range(s_partition, offset, APP_CFG_SLOT_SIZE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "erase slot %d failed: %s", target_slot, esp_err_to_name(err));
        return err;
    }

    err = esp_partition_write(s_partition, offset, record, sizeof(record));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "write slot %d failed: %s", target_slot, esp_err_to_name(err));
        return err;
    }

#if CONFIG_APP_CFG_VERIFY_READBACK
    uint8_t verify[APP_CFG_RECORD_SIZE] __attribute__((aligned(4)));
    err = esp_partition_read(s_partition, offset, verify, sizeof(verify));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "verify read slot %d failed: %s", target_slot, esp_err_to_name(err));
        (void)esp_partition_erase_range(s_partition, offset, APP_CFG_SLOT_SIZE);
        return err;
    }
    if (memcmp(verify, record, sizeof(record)) != 0) {
        ESP_LOGE(TAG, "verify slot %d mismatch", target_slot);
        (void)esp_partition_erase_range(s_partition, offset, APP_CFG_SLOT_SIZE);
        return ESP_FAIL;
    }
#endif

    s_wifi = *wifi;
    s_active_slot = target_slot;
    s_active_seq = seq;
    s_state = APP_CFG_STATE_NORMAL;
    return ESP_OK;
}

esp_err_t app_cfg_init(void) {
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (app_cfg_lock() != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_inited) {
        app_cfg_unlock();
        return ESP_OK;
    }

    app_cfg_codec_defaults(&s_wifi);
    s_state = APP_CFG_STATE_DEFAULTS;
    s_read_only = false;
    s_active_slot = -1;
    s_active_seq = 1;

    const esp_partition_t* part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, APP_CFG_PARTITION_SUBTYPE, CONFIG_APP_CFG_PARTITION_LABEL);
    if (part == NULL) {
        app_cfg_unlock();
        ESP_LOGE(TAG, "partition '%s' not found", CONFIG_APP_CFG_PARTITION_LABEL);
        return ESP_ERR_NOT_FOUND;
    }
    if (part->size < (uint32_t)(APP_CFG_SLOT_SIZE * 2)) {
        app_cfg_unlock();
        ESP_LOGE(TAG, "partition '%s' too small: %" PRIu32 " bytes", CONFIG_APP_CFG_PARTITION_LABEL, part->size);
        return ESP_ERR_INVALID_SIZE;
    }
    s_partition = part;

    app_cfg_slot_info_t slot_a;
    app_cfg_slot_info_t slot_b;
    load_slot(0, &slot_a);
    load_slot(1, &slot_b);

    if (slot_a.status == APP_CFG_SLOT_FUTURE || slot_b.status == APP_CFG_SLOT_FUTURE) {
        s_state = APP_CFG_STATE_READ_ONLY;
        s_read_only = true;
        s_inited = true;
        app_cfg_unlock();
        ESP_LOGW(TAG, "config schema newer than firmware, read-only mode");
        return ESP_OK;
    }

    int chosen = -1;
    if (slot_a.status == APP_CFG_SLOT_VALID && slot_b.status == APP_CFG_SLOT_VALID) {
        if (slot_a.seq == slot_b.seq) {
            ESP_LOGW(TAG, "both slots have same seq (%" PRIu32 "), selecting slot A", slot_a.seq);
        }
        chosen = app_cfg_codec_seq_newer(slot_b.seq, slot_a.seq) ? 1 : 0;
    } else if (slot_a.status == APP_CFG_SLOT_VALID) {
        chosen = 0;
    } else if (slot_b.status == APP_CFG_SLOT_VALID) {
        chosen = 1;
    }

    if (chosen >= 0) {
        const app_cfg_slot_info_t* info = (chosen == 0) ? &slot_a : &slot_b;
        s_wifi = info->wifi;
        s_active_slot = chosen;
        s_active_seq = info->seq;
        s_state = APP_CFG_STATE_NORMAL;
        s_inited = true;
        app_cfg_unlock();
        ESP_LOGI(TAG, "loaded slot %s seq=%" PRIu32, (chosen == 0) ? "A" : "B", info->seq);
        return ESP_OK;
    }

    bool any_corrupt = (slot_a.status == APP_CFG_SLOT_CORRUPT) || (slot_b.status == APP_CFG_SLOT_CORRUPT);
    s_state = any_corrupt ? APP_CFG_STATE_CORRUPT : APP_CFG_STATE_DEFAULTS;
    s_inited = true;
    app_cfg_unlock();
    if (any_corrupt) {
        ESP_LOGW(TAG, "no valid config, using defaults (corrupt records found)");
    } else {
        ESP_LOGI(TAG, "no config stored, using defaults");
    }
    return ESP_OK;
}

bool app_cfg_is_ready(void) { return s_inited; }

app_cfg_state_t app_cfg_get_state(void) { return s_state; }

const char* app_cfg_state_name(app_cfg_state_t state) {
    switch (state) {
        case APP_CFG_STATE_NORMAL:
            return "NORMAL";
        case APP_CFG_STATE_DEFAULTS:
            return "DEFAULTS";
        case APP_CFG_STATE_CORRUPT:
            return "CORRUPT";
        case APP_CFG_STATE_READ_ONLY:
            return "READ_ONLY";
        default:
            return "UNKNOWN";
    }
}

const char* app_cfg_validate_result_name(app_cfg_validate_result_t result) {
    switch (result) {
        case APP_CFG_VALIDATE_OK:
            return "OK";
        case APP_CFG_VALIDATE_INVALID_ARG:
            return "INVALID_ARG";
        case APP_CFG_VALIDATE_INVALID_SSID:
            return "INVALID_SSID";
        case APP_CFG_VALIDATE_INVALID_PASSWORD:
            return "INVALID_PASSWORD";
        case APP_CFG_VALIDATE_INVALID_COMBINATION:
            return "INVALID_COMBINATION";
        default:
            return "UNKNOWN";
    }
}

void app_cfg_wifi_defaults(app_cfg_wifi_t* out) { app_cfg_codec_defaults(out); }

app_cfg_validate_result_t app_cfg_wifi_validate(const app_cfg_wifi_t* cfg) { return app_cfg_codec_validate_wifi(cfg); }

esp_err_t app_cfg_wifi_get(app_cfg_wifi_t* out) {
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (app_cfg_lock() != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        app_cfg_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    *out = s_wifi;
    app_cfg_unlock();
    return ESP_OK;
}

esp_err_t app_cfg_wifi_set(const app_cfg_wifi_t* cfg) {
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (app_cfg_codec_validate_wifi(cfg) != APP_CFG_VALIDATE_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    if (app_cfg_lock() != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        app_cfg_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (s_read_only) {
        app_cfg_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = commit_locked(cfg);
    app_cfg_unlock();
    return err;
}

esp_err_t app_cfg_reset_defaults(void) {
    if (app_cfg_lock() != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_inited) {
        app_cfg_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (s_read_only) {
        app_cfg_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }

    app_cfg_wifi_t defaults;
    app_cfg_codec_defaults(&defaults);
    esp_err_t err = commit_locked(&defaults);
    app_cfg_unlock();
    return err;
}
