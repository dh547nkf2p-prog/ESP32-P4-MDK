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
#include <string.h>

#include "syscfg/syscfg.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "bsp/board.h"
#if CONFIG_ATCMD_ENABLE
#include "atcmd/atcmd.h"
#endif

static const char *TAG = "app";

/* 应用主任务：后续业务在这里展开，或按职责拆成多个任务 */
static void app_main_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "app task started");

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP32-P4-MDK booting, app version %s", bsp_app_version());

    ESP_ERROR_CHECK(bsp_board_init());
    bsp_print_info();

	esp_err_t cfg_err = syscfg_init();          /* §7.1: 失败不阻塞启动 */
    if (cfg_err != ESP_OK) {
        ESP_LOGW(TAG, "syscfg_init failed: %s", esp_err_to_name(cfg_err));
    }
	
#if CONFIG_ATCMD_ENABLE
    ESP_ERROR_CHECK(atcmd_start());
#endif

    BaseType_t ret = xTaskCreate(app_main_task, "app_main", CONFIG_MDK_APP_TASK_STACK_SIZE, NULL,
                                 CONFIG_MDK_APP_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "failed to create app task");
        abort();
    }
}
