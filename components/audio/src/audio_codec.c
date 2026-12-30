#include "audio/audio.h"

#include "bsp/board.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char* TAG = "audio_codec";

#define ES8311_I2C_ADDR 0x18 /* 7-bit */
#define ES8311_REG_CHIP_ID1 0xFD
#define ES8311_REG_CHIP_ID2 0xFE
#define ES8311_REG_VERSION 0xFF
#define ES8311_REG_DAC_VOL 0x32 /* DAC音量 */

static i2c_master_bus_handle_t s_bus;  // 整条I2C总线
static i2c_master_dev_handle_t s_dev;  // device,挂在这条总线上的ES8311设备

esp_err_t audio_codec_i2c_init(void) {
    if (s_dev != NULL) {
        return ESP_OK;
    }

    /* --- 第一步：建I2C master总线-引脚来自mdk_bsp的宏 --- */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BSP_AUDIO_I2C_SDA_GPIO,
        .scl_io_num = BSP_AUDIO_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,  // 毛刺滤波
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus: %s", esp_err_to_name(err));
        return err;
    }

    /* --- 第二步：探测 0x18 有没有人应答(相当于i2cdetect)————验证连线/地址 --- */
    err = i2c_master_probe(s_bus, ES8311_I2C_ADDR, 100); /*100=超时ms*/
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 probe 0x%02X failed: %s", ES8311_I2C_ADDR, esp_err_to_name(err));
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
        return err;
    }
    ESP_LOGI(TAG, "ES8311 found at 0x%02x", ES8311_I2C_ADDR);

    /* --- 第三步：把设备挂到总线上，拿“设备句柄” --- */
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = ES8311_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    err = i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_device: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

/*写寄存器：ES8311的写时序=[寄存器号，数据]两字节发过去*/
esp_err_t audio_codec_write_reg(uint8_t reg, uint8_t val) {
    if (s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 100);
}

/*读寄存器：先发1自己“寄存器号”，紧接着同一次失误读回1字节(重复起始)*/
esp_err_t audio_codec_read_reg(uint8_t reg, uint8_t* val) {
    if (s_dev == NULL || val == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 100);
}

/*自检：
1.读0xFD/0xFE/0xFF 三个ID寄存器->打印
2.写0x32(DAC音量)=0xBF->立刻读回->相等则说明写是通的
3.把原来的音量值写回去*/
esp_err_t audio_codec_i2c_selftest(void) {
    // 读固定的ID和版本号
    uint8_t id1 = 0, id2 = 0, ver = 0;
    audio_codec_read_reg(ES8311_REG_CHIP_ID1, &id1);
    audio_codec_read_reg(ES8311_REG_CHIP_ID2, &id2);
    audio_codec_read_reg(ES8311_REG_VERSION, &ver);
    ESP_LOGI(TAG, "chip id: %02X %02X ver=%02X", id1, id2, ver);

    uint8_t old = 0, back = 0;
    audio_codec_read_reg(ES8311_REG_DAC_VOL, &old);   // 保存音量
    audio_codec_write_reg(ES8311_REG_DAC_VOL, 0xBF);  // 写测试值
    audio_codec_read_reg(ES8311_REG_DAC_VOL, &back);  // 读回来对比
    ESP_LOGI(TAG, "write 0xBF -> read 0x%02X : %s", back, back == 0xBF ? "OK" : "MISMATCH");
    audio_codec_write_reg(ES8311_REG_DAC_VOL, old);  // 还原
    return (back == 0xBF) ? ESP_OK : ESP_FAIL;
}
