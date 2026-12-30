#include "bsp/board.h"

#include <inttypes.h>
#include <stdbool.h>

#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

static const char* TAG = "mdk_bsp";

static bool s_inited = false;

static const char* chip_model_name(esp_chip_model_t model) {
    switch (model) {
        case CHIP_ESP32:
            return "ESP32";
        case CHIP_ESP32S2:
            return "ESP32-S2";
        case CHIP_ESP32S3:
            return "ESP32-S3";
        case CHIP_ESP32C2:
            return "ESP32-C2";
        case CHIP_ESP32C3:
            return "ESP32-C3";
        case CHIP_ESP32C5:
            return "ESP32-C5";
        case CHIP_ESP32C6:
            return "ESP32-C6";
        case CHIP_ESP32H2:
            return "ESP32-H2";
        case CHIP_ESP32P4:
            return "ESP32-P4";
        default:
            return "unknown";
    }
}

esp_err_t bsp_board_init(void) {
    if (s_inited) {
        return ESP_OK;
    }

    /* 后续按顺序在这里初始化板级资源：
     *   1) 供电与复位（LCD / 摄像头 / 音频 codec）
     *   2) I2C / SPI 等总线
     *   3) 显示、触摸、按键、指示灯
     * 初始化失败必须返回错误码，由调用方决定是否 fatal。
     */

    s_inited = true;
    ESP_LOGD(TAG, "board %s initialized", bsp_board_name());
    return ESP_OK;
}

void bsp_print_info(void) {
#if CONFIG_MDK_BSP_PRINT_INFO_ON_BOOT
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);

    ESP_LOGI(TAG, "board     : %s", bsp_board_name());
    ESP_LOGI(TAG, "chip      : %s, %d core(s), rev v%d.%d", chip_model_name(chip.model), chip.cores,
             chip.revision / 100, chip.revision % 100);
    ESP_LOGI(TAG, "flash     : %" PRIu32 " MB", flash_size / (1024 * 1024));
    ESP_LOGI(TAG, "app       : %s", bsp_app_version());
    ESP_LOGI(TAG, "free heap : %" PRIu32 " bytes, minimum %" PRIu32 " bytes", esp_get_free_heap_size(),
             esp_get_minimum_free_heap_size());
#if CONFIG_SPIRAM
    ESP_LOGI(TAG, "psram     : %u KiB total, %u KiB free",
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
#else
    ESP_LOGW(TAG, "psram     : not enabled (CONFIG_SPIRAM=n)");
#endif
#endif
}

const char* bsp_board_name(void) { return CONFIG_MDK_BSP_BOARD_NAME; }

const char* bsp_app_version(void) { return esp_app_get_description()->version; }

esp_err_t bsp_audio_pa_set(bool on) {
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BSP_AUDIO_PA_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }
    return gpio_set_level(BSP_AUDIO_PA_CTRL_GPIO, on ? 1 : 0);
}