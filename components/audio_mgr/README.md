# audio_mgr

ESP32-P4-MDK 的音频管理组件：初始化板载 ES8311 + I2S，提供“麦克风 -> 扬声器”回环测试。

## 职责

- `audio_mgr_init()`：探测 ES8311、建 I2S 全双工通道、打开播放/录音流、设音量/麦克风增益并打开 PA；
- `audio_mgr_loopback_start()`：创建任务，把麦克风收到的数据一直写到扬声器（永久运行，直到复位）；
- 可选 `CONFIG_AUDIO_MGR_LOOPBACK_TEST`：开机自动进入回环测试模式。

音频格式固定为 Kconfig 默认值（16 kHz / 16 bit / 立体声）；不提供 AT 命令，也不做录音落盘。

## 依赖

- `mdk_bsp`：引脚 Kconfig、I2C 总线、codec 探测、PA 使能；
- `espressif/esp_codec_dev`（`idf_component.yml` 引入）：ES8311 驱动与 I2S 数据接口；
- `esp_driver_i2s`：I2S 全双工通道。

## 对外接口

见 `include/audio_mgr/audio_mgr.h`：`audio_mgr_init()`、`audio_mgr_loopback_start()`。

配置项见 `Kconfig`，设计说明与验证步骤见 `docs/audio_module.md`。
