#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 初始化音频：探测 ES8311、建 I2S 全双工通道、打开播放/录音流，
 * 按 Kconfig 设置音量/麦克风增益并打开功放 PA。
 * 成功后可重复调用；失败返回错误码且不再重试（需复位）。
 * 若 CONFIG_AUDIO_MGR_LOOPBACK_TEST=y，随后自动启动回环任务。
 */
esp_err_t audio_mgr_init(void);

/** 启动“麦克风 -> 扬声器”回环任务（永久运行，直到复位）；需先 init 成功，可重复调用。 */
esp_err_t audio_mgr_loopback_start(void);

#ifdef __cplusplus
}
#endif
