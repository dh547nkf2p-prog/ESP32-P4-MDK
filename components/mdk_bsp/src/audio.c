/*
 * ESP32-P4-MDK 板级音频资源实现
 *
 * 本文件只做三件板级事情：
 *   1) 按 Kconfig 创建音频 codec 所在的 I2C 主总线
 *   2) 探测 codec 的 7 位 I2C 地址是否有应答
 *   3) 控制功放 PA 的使能 GPIO
 *
 * codec 驱动、I2S 通道、音频数据流全部在 audio_mgr 组件内部完成。
 */

#include "bsp/audio.h"

#include <stddef.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "sdkconfig.h"

#if CONFIG_MDK_BSP_AUDIO_PA_ACTIVE_HIGH
#define AUDIO_PA_ACTIVE_HIGH true
#else
#define AUDIO_PA_ACTIVE_HIGH false
#endif

static const char* TAG = "mdk_bsp_audio";

static const bsp_audio_hw_t s_hw = {
    .i2c_port = CONFIG_MDK_BSP_AUDIO_I2C_PORT,
    .i2c_sda_gpio = CONFIG_MDK_BSP_AUDIO_I2C_SDA,
    .i2c_scl_gpio = CONFIG_MDK_BSP_AUDIO_I2C_SCL,
    .codec_i2c_addr = (uint8_t)CONFIG_MDK_BSP_AUDIO_CODEC_ADDR,
    .i2s_port = CONFIG_MDK_BSP_AUDIO_I2S_PORT,
    .i2s_mclk_gpio = CONFIG_MDK_BSP_AUDIO_I2S_MCLK,
    .i2s_bclk_gpio = CONFIG_MDK_BSP_AUDIO_I2S_BCLK,
    .i2s_ws_gpio = CONFIG_MDK_BSP_AUDIO_I2S_WS,
    .i2s_dout_gpio = CONFIG_MDK_BSP_AUDIO_I2S_DOUT,
    .i2s_din_gpio = CONFIG_MDK_BSP_AUDIO_I2S_DIN,
    .pa_gpio = CONFIG_MDK_BSP_AUDIO_PA_GPIO,
    .pa_active_high = AUDIO_PA_ACTIVE_HIGH,
    .sample_rate = CONFIG_MDK_BSP_AUDIO_SAMPLE_RATE,
    .bits_per_sample = 16,
    .channels = 2,
};

static bsp_i2c_bus_t* s_i2c_bus;
static bool s_pa_ready;

const bsp_audio_hw_t* bsp_audio_hw(void) { return &s_hw; }

bsp_i2c_bus_t* bsp_audio_i2c_bus(void) {
    if (s_i2c_bus != NULL) {
        return s_i2c_bus;
    }

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = s_hw.i2c_port,
        .sda_io_num = s_hw.i2c_sda_gpio,
        .scl_io_num = s_hw.i2c_scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed (port=%d SDA=%d SCL=%d): %s", s_hw.i2c_port, s_hw.i2c_sda_gpio,
                 s_hw.i2c_scl_gpio, esp_err_to_name(err));
        return NULL;
    }

    s_i2c_bus = (bsp_i2c_bus_t*)bus;
    ESP_LOGI(TAG, "I2C%d ready: SDA=%d SCL=%d", s_hw.i2c_port, s_hw.i2c_sda_gpio, s_hw.i2c_scl_gpio);
    return s_i2c_bus;
}

esp_err_t bsp_audio_codec_probe(void) {
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)bsp_audio_i2c_bus();
    if (bus == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = i2c_master_probe(bus, s_hw.codec_i2c_addr, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "codec not found at I2C 0x%02X (SDA=%d SCL=%d): %s", (unsigned)s_hw.codec_i2c_addr,
                 s_hw.i2c_sda_gpio, s_hw.i2c_scl_gpio, esp_err_to_name(err));
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "codec found at I2C 0x%02X", (unsigned)s_hw.codec_i2c_addr);
    return ESP_OK;
}

esp_err_t bsp_audio_pa_enable(bool enable) {
    if (s_hw.pa_gpio < 0) {
        return ESP_OK;
    }

    if (!s_pa_ready) {
        const gpio_config_t io_conf = {
            .pin_bit_mask = 1ULL << s_hw.pa_gpio,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t err = gpio_config(&io_conf);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "PA gpio_config failed (GPIO%d): %s", s_hw.pa_gpio, esp_err_to_name(err));
            return err;
        }
        /* 先置为关闭电平，避免上电瞬间的爆音 */
        gpio_set_level(s_hw.pa_gpio, s_hw.pa_active_high ? 0 : 1);
        s_pa_ready = true;
    }

    const int level = (enable == s_hw.pa_active_high) ? 1 : 0;
    return gpio_set_level(s_hw.pa_gpio, level);
}
