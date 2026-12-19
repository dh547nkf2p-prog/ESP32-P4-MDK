/*
 * ESP32-P4-MDK 应用入口
 *
 * 约定（乐鑫工程规范）：
 *   app_main 只负责"初始化外设 -> 装配组件 -> 启动任务"，随后立即返回。
 *   真正的业务逻辑放在 components/ 下的组件里，main 不堆积实现代码。
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "app_cfg/app_cfg.h"
#include "audio_mgr/audio_mgr.h"
#include "bsp/board.h"
#if CONFIG_ATCMD_ENABLE
#include "atcmd/atcmd.h"
#endif
#include "wifi_mgr/wifi_mgr.h"

static const char* TAG = "app";

/* 应用主任务：后续业务在这里展开，或按职责拆成多个任务 */
static void app_main_task(void* arg) {
    (void)arg;
    ESP_LOGI(TAG, "app task started");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "ESP32-P4-MDK booting, app version %s", bsp_app_version());

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    if (nvs_err != ESP_OK) {
        ESP_LOGE(TAG, "nvs init failed: %s", esp_err_to_name(nvs_err));
    }

    ESP_ERROR_CHECK(bsp_board_init());
    bsp_print_info();

    esp_err_t cfg_err = app_cfg_init();
    if (cfg_err != ESP_OK) {
        ESP_LOGE(TAG, "app_cfg init failed: %s", esp_err_to_name(cfg_err));
    } else {
        app_cfg_wifi_t wifi_cfg = {0};
        if (app_cfg_wifi_get(&wifi_cfg) == ESP_OK) {
            ESP_LOGI(TAG, "app_cfg state=%s provisioned=%d auto_connect=%d", app_cfg_state_name(app_cfg_get_state()),
                     wifi_cfg.ssid[0] != '\0', wifi_cfg.auto_connect);
        }
    }

#if CONFIG_ATCMD_ENABLE
    ESP_ERROR_CHECK(atcmd_start());
#endif

    esp_err_t audio_err = audio_mgr_init();
    if (audio_err != ESP_OK) {
        ESP_LOGE(TAG, "audio init failed: %s", esp_err_to_name(audio_err));
    }

    esp_err_t wifi_err = wifi_mgr_init();
    if (wifi_err == ESP_OK) {
        wifi_err = wifi_mgr_start();
    }
    if (wifi_err != ESP_OK) {
        ESP_LOGE(TAG, "wifi init/start failed: %s", esp_err_to_name(wifi_err));
    }

    BaseType_t ret = xTaskCreate(app_main_task, "app_main", CONFIG_MDK_APP_TASK_STACK_SIZE, NULL,
                                 CONFIG_MDK_APP_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "failed to create app task");
        abort();
    }
}
