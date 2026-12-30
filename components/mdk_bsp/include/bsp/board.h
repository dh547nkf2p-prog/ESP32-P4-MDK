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
const char* bsp_board_name(void);

/** 固件版本号（app_desc.version）。 */
const char* bsp_app_version(void);

/*---音频codec(ES8311)板级引脚---*/
#define BSP_AUDIO_I2C_SCL_GPIO 8
#define BSP_AUDIO_I2C_SDA_GPIO 7
#define BSP_AUDIO_I2S_MCLK_GPIO 13
#define BSP_AUDIO_I2S_BCLK_GPIO 12
#define BSP_AUDIO_I2S_WS_GPIO 10
#define BSP_AUDIO_I2S_DOUT_GPIO 9 /*ESP32-P4 -> ES8311 DSDIN */
#define BSP_AUDIO_I2S_DIN_GPIO 11 /*ES8311 ASDOUT -> ESP32-P4*/
#define BSP_AUDIO_PA_CTRL_GPIO 53 /* NS4150B CTRL,高 = 使能*/

/*---功放使能(GPIO53): on=true 打开*/
esp_err_t bsp_audio_pa_set(bool on);

#ifdef __cplusplus
}
#endif
