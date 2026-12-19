/*
 * ESP32-P4-MDK 板级音频资源接口
 *
 * 只描述“板子怎么接”：引脚、I2C 总线、codec 探测、功放使能。
 * 不包含 codec 驱动、I2S 通道或任何音频业务流程——这些属于 audio_mgr 组件。
 *
 * 引脚默认值见 mdk_bsp 的 Kconfig（按板载 ES8311 参考接法填写），
 * 上板前请与 MDK 原理图核对，不一致时只改 Kconfig。
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 不透明的 I2C 主总线句柄：只用于传给外设驱动（如 esp_codec_dev 的 bus_handle），不要解引用。 */
typedef struct bsp_i2c_bus bsp_i2c_bus_t;

/** 板载音频硬件描述（来自 Kconfig，运行期只读）。 */
typedef struct {
    int i2c_port;            /**< codec 控制 I2C 端口 */
    int i2c_sda_gpio;        /**< I2C SDA 引脚 */
    int i2c_scl_gpio;        /**< I2C SCL 引脚 */
    uint8_t codec_i2c_addr;  /**< codec 7 位 I2C 地址 */
    int i2s_port;            /**< I2S 端口 */
    int i2s_mclk_gpio;       /**< I2S MCLK 引脚 */
    int i2s_bclk_gpio;       /**< I2S BCLK 引脚 */
    int i2s_ws_gpio;         /**< I2S WS(LRCK) 引脚 */
    int i2s_dout_gpio;       /**< I2S DOUT 引脚（P4 -> codec） */
    int i2s_din_gpio;        /**< I2S DIN 引脚（codec -> P4） */
    int pa_gpio;             /**< 功放使能引脚，-1 表示无 */
    bool pa_active_high;     /**< PA 是否高电平使能 */
    uint32_t sample_rate;    /**< 默认采样率(Hz) */
    uint8_t bits_per_sample; /**< 默认位宽 */
    uint8_t channels;        /**< 默认声道数 */
} bsp_audio_hw_t;

/** 获取只读的板载音频硬件描述。 */
const bsp_audio_hw_t* bsp_audio_hw(void);

/**
 * 懒创建并返回音频 codec 所在的 I2C 主总线句柄（同一条总线可被触摸/显示复用）。
 * 失败返回 NULL。
 */
bsp_i2c_bus_t* bsp_audio_i2c_bus(void);

/**
 * 探测 codec 是否在线（I2C 地址来自 Kconfig，7 位）。
 * 成功返回 ESP_OK，无应答返回 ESP_ERR_NOT_FOUND。
 */
esp_err_t bsp_audio_codec_probe(void);

/** 功放 PA 使能；pa_gpio < 0 时为空操作。 */
esp_err_t bsp_audio_pa_enable(bool enable);

#ifdef __cplusplus
}
#endif
