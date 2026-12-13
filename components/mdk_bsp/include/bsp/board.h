/*
 * ESP32-P4-MDK 板级支持包（BSP）对外接口
 *
 * 本组件是工程中唯一允许直接操作板级硬件（GPIO/I2C/SPI/DSI 等）的地方。
 * 上层组件只通过本头文件与硬件交互，不得直接调用 esp_driver_* 。
 */

#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化板载硬件（电源、时钟、总线、外设）。可重复调用，仅首次生效。 */
esp_err_t bsp_board_init(void);

/** 打印板级信息（芯片、Flash、堆、工程版本）。 */
void bsp_print_info(void);

/** 当前板型名称，来自 menuconfig 的 CONFIG_MDK_BSP_BOARD_NAME。 */
const char *bsp_board_name(void);

/** 固件版本号（app_desc.version）。 */
const char *bsp_app_version(void);

#ifdef __cplusplus
}
#endif
