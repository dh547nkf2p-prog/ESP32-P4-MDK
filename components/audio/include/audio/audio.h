#pragma once
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus

extern "C" {
#endif
/*建I2C master bus 并检测 ES8311(0x18)*/
esp_err_t audio_codec_i2c_init(void);
/*写寄存器*/
esp_err_t audio_codec_write_reg(uint8_t reg, uint8_t val);
/*读寄存器*/
esp_err_t audio_codec_read_reg(uint8_t reg, uint8_t* val);
/*--- 自检：读chip id + 写回读；成功返回ESP_OK ---*/
esp_err_t audio_codec_i2c_selftest(void);
#ifdef __cplusplus
}

#endif