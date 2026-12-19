/*
 * audio_mgr：ESP32-P4-MDK 音频管理
 *
 * 初始化板载 ES8311 + I2S，并提供“麦克风 -> 扬声器”回环（回环测试模式）。
 * 音频格式固定为 Kconfig 默认值（16 kHz / 16 bit / 立体声）。
 *
 * 板级资源（引脚、I2C 总线、codec 探测、PA）由 mdk_bsp 提供。
 */

#include "audio_mgr/audio_mgr.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>

#include "bsp/audio.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define AUDIO_MCLK_MULTIPLE I2S_MCLK_MULTIPLE_256

/* 回环块大小：512 帧 = 2048 字节（16 kHz 下约 32 ms），放内部 RAM */
#define AUDIO_BLOCK_FRAMES 512U
#define AUDIO_FRAME_BYTES 4U /* 左右声道各 16 bit */
#define AUDIO_BLOCK_BYTES (AUDIO_BLOCK_FRAMES * AUDIO_FRAME_BYTES)

#define AUDIO_LOOP_TASK_STACK 4096
#define AUDIO_LOOP_TASK_PRIO 5

static const char* TAG = "audio_mgr";

static bool s_inited;
static bool s_init_failed;
static bool s_loop_started;
static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static const audio_codec_data_if_t* s_data_if;
static esp_codec_dev_handle_t s_speaker;
static esp_codec_dev_handle_t s_mic;

static const audio_codec_if_t* es8311_new(const audio_codec_ctrl_if_t* ctrl_if, const audio_codec_gpio_if_t* gpio_if,
                                          esp_codec_dec_work_mode_t mode) {
    es8311_codec_cfg_t cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = mode,
        .pa_pin = -1, /* PA 由 mdk_bsp 控制 */
        .master_mode = false,
        .use_mclk = true,
        .no_dac_ref = true, /* 录音右声道不回填 DAC 输出 */
        .hw_gain =
            {
                .pa_voltage = 5.0,
                .codec_dac_voltage = 3.3,
            },
    };
    return es8311_codec_new(&cfg);
}

static esp_err_t audio_i2s_init(const bsp_audio_hw_t* hw) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(hw->i2s_port, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx, &s_rx);
    if (err != ESP_OK) {
        return err;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(hw->sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = hw->i2s_mclk_gpio,
                .bclk = hw->i2s_bclk_gpio,
                .ws = hw->i2s_ws_gpio,
                .dout = hw->i2s_dout_gpio,
                .din = hw->i2s_din_gpio,
            },
    };
    std_cfg.clk_cfg.mclk_multiple = AUDIO_MCLK_MULTIPLE;

    err = i2s_channel_init_std_mode(s_tx, &std_cfg);
    if (err == ESP_OK) {
        err = i2s_channel_init_std_mode(s_rx, &std_cfg);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_rx);
    }
    if (err != ESP_OK) {
        return err;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {.port = (uint8_t)hw->i2s_port, .rx_handle = s_rx, .tx_handle = s_tx};
    s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (s_data_if == NULL) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "I2S%d ready: MCLK=%d BCLK=%d WS=%d DOUT=%d DIN=%d, %" PRIu32 " Hz", hw->i2s_port, hw->i2s_mclk_gpio,
             hw->i2s_bclk_gpio, hw->i2s_ws_gpio, hw->i2s_dout_gpio, hw->i2s_din_gpio, hw->sample_rate);
    return ESP_OK;
}

static esp_err_t audio_codec_init(const bsp_audio_hw_t* hw) {
    const audio_codec_gpio_if_t* gpio_if = audio_codec_new_gpio();
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = (uint8_t)hw->i2c_port,
        .addr = (uint8_t)(hw->codec_i2c_addr << 1), /* esp_codec_dev 按 8 位地址处理 */
        .bus_handle = (void*)bsp_audio_i2c_bus(),
    };
    const audio_codec_ctrl_if_t* ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (gpio_if == NULL || ctrl_if == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const audio_codec_if_t* speaker_if = es8311_new(ctrl_if, gpio_if, ESP_CODEC_DEV_WORK_MODE_DAC);
    const audio_codec_if_t* mic_if = es8311_new(ctrl_if, gpio_if, ESP_CODEC_DEV_WORK_MODE_BOTH);
    if (speaker_if == NULL || mic_if == NULL) {
        return ESP_FAIL;
    }

    esp_codec_dev_cfg_t speaker_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = speaker_if,
        .data_if = s_data_if,
    };
    esp_codec_dev_cfg_t mic_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = mic_if,
        .data_if = s_data_if,
    };
    s_speaker = esp_codec_dev_new(&speaker_cfg);
    s_mic = esp_codec_dev_new(&mic_cfg);
    return (s_speaker != NULL && s_mic != NULL) ? ESP_OK : ESP_FAIL;
}

/* 打开播放/录音流并应用音量、麦克风增益，最后打开 PA */
static esp_err_t audio_stream_open(const bsp_audio_hw_t* hw) {
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = hw->bits_per_sample,
        .channel = hw->channels,
        .sample_rate = hw->sample_rate,
        .mclk_multiple = 0, /* 0 -> 256，与 ES8311 默认分频一致 */
    };
    if (esp_codec_dev_open(s_speaker, &fs) != ESP_CODEC_DEV_OK || esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK) {
        return ESP_FAIL;
    }

    int rc = esp_codec_dev_set_out_vol(s_speaker, CONFIG_AUDIO_MGR_VOLUME);
    if (rc == ESP_CODEC_DEV_OK) {
        rc = esp_codec_dev_set_out_mute(s_speaker, false);
    }
    if (rc == ESP_CODEC_DEV_OK) {
        rc = esp_codec_dev_set_in_gain(s_mic, (float)CONFIG_AUDIO_MGR_MIC_GAIN_DB);
    }
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "codec setting failed: %d", rc);
    }

    vTaskDelay(pdMS_TO_TICKS(5)); /* 等 codec 输出稳定再开 PA，避免爆音 */
    return bsp_audio_pa_enable(true);
}

static void audio_loop_task(void* arg) {
    (void)arg;
    int16_t* buf = heap_caps_malloc(AUDIO_BLOCK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        ESP_LOGE(TAG, "loopback: no memory");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "loopback: mic -> speaker");
    uint32_t err_count = 0;
    while (true) {
        if (esp_codec_dev_read(s_mic, buf, AUDIO_BLOCK_BYTES) == ESP_CODEC_DEV_OK &&
            esp_codec_dev_write(s_speaker, buf, AUDIO_BLOCK_BYTES) == ESP_CODEC_DEV_OK) {
            continue;
        }
        err_count++;
        if (err_count == 1 || (err_count % 100U) == 0) {
            ESP_LOGW(TAG, "loopback io failed (x%" PRIu32 ")", err_count);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t audio_mgr_init(void) {
    if (s_inited) {
        return ESP_OK;
    }
    if (s_init_failed) {
        return ESP_ERR_INVALID_STATE;
    }

    const bsp_audio_hw_t* hw = bsp_audio_hw();
    esp_err_t err = bsp_audio_codec_probe();
    if (err == ESP_OK) {
        err = audio_i2s_init(hw);
    }
    if (err == ESP_OK) {
        err = audio_codec_init(hw);
    }
    if (err == ESP_OK) {
        err = audio_stream_open(hw);
    }
    if (err != ESP_OK) {
        s_init_failed = true;
        ESP_LOGE(TAG, "init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_inited = true;
    ESP_LOGI(TAG, "audio ready: %" PRIu32 " Hz, vol=%d, mic_gain=%d dB", hw->sample_rate, CONFIG_AUDIO_MGR_VOLUME,
             CONFIG_AUDIO_MGR_MIC_GAIN_DB);

#if CONFIG_AUDIO_MGR_LOOPBACK_TEST
    audio_mgr_loopback_start();
#endif
    return ESP_OK;
}

esp_err_t audio_mgr_loopback_start(void) {
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_loop_started) {
        return ESP_OK;
    }
    if (xTaskCreate(audio_loop_task, "audio_mgr_loop", AUDIO_LOOP_TASK_STACK, NULL, AUDIO_LOOP_TASK_PRIO, NULL) !=
        pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_loop_started = true;
    return ESP_OK;
}
