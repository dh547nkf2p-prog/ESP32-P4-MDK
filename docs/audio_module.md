# ESP32-P4-MDK 音频模块开发文档

> 适用范围：ESP32-P4-MDK（ESP-IDF v6.1.1 / 目标芯片 esp32p4 / Flash 16 MB）
> 硬件前提：板载 ES8311 音频 codec + 功放 PA，I2S 全双工连接 ESP32-P4
> 对应代码：`components/mdk_bsp`（板级资源）、`components/audio_mgr`（音频管理）
> 文档定位：模块开发基线，改代码前先读本文，改完同步本文

## 目录

1. [背景与目标](#1-背景与目标)
2. [总体架构](#2-总体架构)
3. [mdk_bsp：板级音频资源](#3-mdk_bsp板级音频资源)
4. [audio_mgr：音频管理](#4-audio_mgr音频管理)
5. [配置项与依赖](#5-配置项与依赖)
6. [启动集成与文件清单](#6-启动集成与文件清单)
7. [可靠性与安全](#7-可靠性与安全)
8. [测试与验收](#8-测试与验收)
9. [实施阶段](#9-实施阶段)
10. [已知限制与后续](#10-已知限制与后续)
11. [参考资料](#11-参考资料)

---

## 1. 背景与目标

### 1.1 硬件前提

- **Codec**：ES8311，I2C **7 位地址 0x18**（`esp_codec_dev` 内部按 8 位地址处理，需左移一位）；
- **I2S**：Philips 标准格式，16 bit，立体声槽；
  - `MCLK = 256 × 采样率`（必须与 ES8311 驱动内部 `mclk_div = 256` 一致，否则变调）
  - `BCLK = 32 × 采样率`（16 bit × 2 声道）
  - 默认采样率 16 kHz；
- **功放 PA**：独立使能脚，高电平使能（具体极性由 Kconfig 配置）；
- **板载参考接法**（首次上板前与 MDK 原理图核对，不一致只改 `mdk_bsp` 的 Kconfig）：

| 信号 | GPIO | 信号 | GPIO |
| --- | --- | --- | --- |
| I2C SDA | 7 | I2S MCLK | 13 |
| I2C SCL | 8 | I2S BCLK | 12 |
| I2S WS(LRCK) | 10 | I2S DOUT（P4 → codec） | 9 |
| I2S DIN（codec → P4） | 11 | PA 使能（高有效） | 53 |

### 1.2 功能范围

本期（Phase 1）只做一件事：**初始化音频通路 + 麦克风 → 扬声器回环**。

- `audio_mgr_init()`：探测 codec、建 I2S 全双工通道、打开 ES8311 播放/录音流、
  设音量与麦克风增益、打开 PA；
- `audio_mgr_loopback_start()`：创建常驻任务，把麦克风数据持续写到扬声器；
- 可选的回环测试模式 `CONFIG_AUDIO_MGR_LOOPBACK_TEST`：开机自动启动回环任务。

明确**不做**（后续需求出现再加）：

- AT 命令（音频是板内能力，由应用直接调 C API；AT 通道只服务对外协议类模块）；
- 测试音生成、录音统计（RMS/峰值）、运行期音量/采样率 API、状态快照；
- WAV/文件播放、录音落盘、语音前端（AEC/NS/VAD）、PDM 麦 / 多麦。

### 1.3 参考范围

参考实现只采用**硬件事实**（芯片型号、I2C 地址、参考板引脚、MCLK 约定），
**不照搬**参考例程或参考 BSP 的组件划分、接口命名与代码组织：

- Waveshare ESP32-P4-Platform `12_I2SCodec` 例程（ESP-IDF v6.1.1）：
  <https://github.com/waveshareteam/ESP32-P4-Platform/tree/main/examples/esp-idf/12_I2SCodec>
- 乐鑫官方组件（ESP Component Registry，`espressif` 命名空间，Apache-2.0）：
  `espressif/esp_codec_dev`（`~1.5.0`，以 `dependencies.lock` 为准），
  来源 ESP-ADF 的 `components/esp_codec_dev`，只当 ES8311 驱动 + I2S 数据接口用。

---

## 2. 总体架构

### 2.1 分层结构

```
                         main（装配）
                            │
                            ▼
        audio_mgr（业务/管理：I2S 通道 + ES8311，经 esp_codec_dev；回环任务）
                            │
                            ▼
        mdk_bsp（板级资源：引脚 Kconfig、共享 I2C 总线、codec 探测、PA 使能）
                            │
                            ▼
        ESP-IDF：esp_driver_i2c / esp_driver_i2s / esp_driver_gpio
        乐鑫官方组件：espressif/esp_codec_dev（I2S data if + ES8311 驱动）
```

单向依赖：`main → audio_mgr → mdk_bsp → ESP-IDF`。

| 层 | 只回答的问题 | 明确不做 |
| --- | --- | --- |
| `mdk_bsp` | 板子怎么接：引脚、I2C 总线、codec 地址、PA | codec 驱动、I2S 通道、音频业务；**不依赖 esp_codec_dev** |
| `audio_mgr` | 音频通路怎么开、怎么用 | 直接操作 GPIO、直接 include `driver/i2c*.h` |

设计取舍（与参考实现的有意差异）：

1. 参考 BSP 把 `esp_codec_dev_handle_t` 暴露给上层；本工程 BSP 不依赖 esp_codec_dev，
   只暴露板级资源（引脚描述、不透明 I2C 总线句柄 `bsp_i2c_bus_t *`、codec 探测、PA 使能）；
2. 参考实现让 codec 驱动经 `pa_pin` 控制功放；本工程 **PA 由 `mdk_bsp` 统一控制**
   （ES8311 配置 `pa_pin = -1` 不接管），由 `audio_mgr` 按“先配置 codec，等 5 ms，再开 PA”的
   顺序调用，避免两处碰同一个 GPIO；
3. 音频不做 AT 命令，保持组件依赖干净（`audio_mgr` 不依赖 `atcmd`）。

### 2.2 组件职责

| 组件 | 职责 | 主要依赖 |
| --- | --- | --- |
| `components/mdk_bsp` | 音频板级资源：引脚 Kconfig、I2C 主总线（懒创建）、codec 探测、PA 使能 | `esp_driver_i2c`、`esp_driver_gpio` |
| `components/audio_mgr` | I2S 全双工通道、ES8311 播放/录音设备、音频格式、PA 先后顺序、回环任务 | `mdk_bsp`、`esp_driver_i2s`、`esp_codec_dev` |
| `main` | 初始化与装配：`audio_mgr_init()`，失败只打印不阻塞启动 | 上述组件 |

### 2.3 对外接口

```c
/* components/audio_mgr/include/audio_mgr/audio_mgr.h */
esp_err_t audio_mgr_init(void);          /* 成功后可重复调用；失败返回错误码且不再重试（需复位） */
esp_err_t audio_mgr_loopback_start(void);/* 需先 init 成功；启动后永久运行，可重复调用 */
```

调用约定：

- `audio_mgr_init()` 只能由初始化上下文（`main`）调用一次；失败后再次调用返回
  `ESP_ERR_INVALID_STATE`；
- `audio_mgr_loopback_start()` 返回 `ESP_OK` 后回环在独立任务中运行，调用者立即返回；
- 当前不提供 stop/close，回环运行到复位为止（Phase 1 定位：验证通路）。

---

## 3. mdk_bsp：板级音频资源

### 3.1 对外接口

```c
/* components/mdk_bsp/include/bsp/audio.h */
typedef struct bsp_i2c_bus bsp_i2c_bus_t;        /* 不透明 I2C 总线句柄，只用于传给外设驱动 */
typedef struct { ... } bsp_audio_hw_t;           /* 引脚、地址、默认格式（来自 Kconfig） */

const bsp_audio_hw_t *bsp_audio_hw(void);
bsp_i2c_bus_t *bsp_audio_i2c_bus(void);          /* 懒创建共享 I2C 主总线，失败返回 NULL */
esp_err_t bsp_audio_codec_probe(void);           /* 探测 7 位地址；无应答返回 ESP_ERR_NOT_FOUND */
esp_err_t bsp_audio_pa_enable(bool enable);      /* PA 使能；pa_gpio < 0 时为空操作 */
```

### 3.2 引脚与默认格式（Kconfig）

见 5.1 表格。`bits_per_sample` 固定 16、`channels` 固定 2（写在 `audio.c` 的
`s_hw` 初始化里），采样率取 `MDK_BSP_AUDIO_SAMPLE_RATE`。

### 3.3 I2C 总线与 codec 探测

- `bsp_audio_i2c_bus()` 懒创建 `i2c_new_master_bus()`（`glitch_ignore_cnt = 7`，
  开内部上拉）；同一条总线后续可被触摸/显示复用；
- `bsp_audio_codec_probe()` 用 `i2c_master_probe()` 检查 7 位地址是否有 ACK；
  失败日志会打印实际 SDA/SCL 引脚：
  `codec not found at I2C 0x18 (SDA=7 SCL=8): ...`
- 成功后打印 `codec found at I2C 0x18`，这是上板排错的第一道判定。

### 3.4 PA 控制

- 首次调用 `bsp_audio_pa_enable()` 时把 PA 引脚配成输出，并先置为**关闭电平**（防上电爆音），
  之后按 `pa_active_high` 换算电平；
- `MDK_BSP_AUDIO_PA_GPIO = -1` 表示无 PA 控制脚，函数直接返回 `ESP_OK`。

---

## 4. audio_mgr：音频管理

### 4.1 I2S 通道

`audio_i2s_init()`：

- `i2s_new_channel()` 一次建 TX/RX 全双工通道，`auto_clear = true`（清 DMA 旧数据）；
- `I2S_STD_CLK_DEFAULT_CONFIG(采样率)` + `I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(16 bit, 立体声)`；
- `mclk_multiple = 256`（`AUDIO_MCLK_MULTIPLE`）；
- TX/RX 共用 MCLK/BCLK/WS 五个引脚（来自 `bsp_audio_hw()`）；
- 通道使能后创建 `audio_codec_new_i2s_data()` 数据接口。

> IDF 全双工模式下，后初始化的 RX 会被自动切成 slave 共用 TX 时钟，日志会出现
> `W i2s_common: the rx channel on I2S0 is switched from master to slave for full-duplex mode`，
> 属预期行为。

### 4.2 ES8311 与 esp_codec_dev

`espressif/esp_codec_dev` 是乐鑫官方维护的音频 codec 设备抽象组件：把各家的 codec 芯片
（ES8311、ES8388、ES7210…）的控制细节与 I2S 数据搬运封装成统一的 `esp_codec_dev_*` API
（open/close/read/write/set_out_vol/set_in_gain/mute…）。本模块只用它做两件事：
ES8311 寄存器初始化与 I2S 数据读写；设备划分、PA 时序、回环任务都是本工程自己实现的。

`audio_codec_init()` 创建两个 ES8311 设备对象（同一颗 codec）：

| 设备对象 | dev_type | codec_mode | 用途 |
| --- | --- | --- | --- |
| `s_speaker` | `ESP_CODEC_DEV_TYPE_OUT` | `WORK_MODE_DAC` | 播放 |
| `s_mic` | `ESP_CODEC_DEV_TYPE_IN` | `WORK_MODE_BOTH` | 录音 |

关键配置（`es8311_new()`）：

| 字段 | 值 | 说明 |
| --- | --- | --- |
| `pa_pin` | -1 | PA 由 `mdk_bsp` 控制，codec 驱动不经手 GPIO |
| `master_mode` | false | P4 出 MCLK/BCLK/WS，codec 做 slave |
| `use_mclk` | true | 用外部 MCLK（256×fs） |
| `no_dac_ref` | true | 录音右声道不回填 DAC 输出（否则播放残留混进录音） |
| `hw_gain` | PA 5.0 V / DAC 3.3 V | 与板级供电一致，用于内部增益换算 |
| `addr` | `0x18 << 1` | esp_codec_dev 的 I2C 控制层按 8 位地址处理 |

### 4.3 打开流程与 PA 时序

`audio_stream_open()` 顺序固定：

1. `esp_codec_dev_open(s_speaker, &fs)`、`esp_codec_dev_open(s_mic, &fs)`，
   `fs = {16 bit, 2 ch, 采样率, mclk_multiple = 0}`（0 表示沿用 I2S 的 256）；
2. `esp_codec_dev_set_out_vol(speaker, CONFIG_AUDIO_MGR_VOLUME)`；
3. `esp_codec_dev_set_out_mute(speaker, false)`；
4. `esp_codec_dev_set_in_gain(mic, CONFIG_AUDIO_MGR_MIC_GAIN_DB)`；
5. `vTaskDelay(5 ms)` 等 codec 输出稳定；
6. `bsp_audio_pa_enable(true)`。

任一 codec 设置失败只打印告警（`codec setting failed: %d`），不中断；打开失败或
PA 使能失败会让 `audio_mgr_init()` 返回错误。

### 4.4 回环任务

`audio_mgr_loopback_start()` 创建任务 `audio_mgr_loop`（栈 4096、优先级 5）：

```
malloc 2048B 内部 RAM（512 帧，16 kHz 下约 32 ms）
loop:
    esp_codec_dev_read(s_mic, buf, 2048)
    esp_codec_dev_write(s_speaker, buf, 2048)
    任一失败：计数 +1，首次及每 100 次打 WARN，退避 100 ms 后重试
```

- 数据格式为 16 bit 立体声交织，读什么写什么，不做处理；
- 缓冲区只分配一次，任务常驻直到复位；
- 未做 stop：Phase 1 的回环就是“通电即通”的验证手段。

### 4.5 并发与生命周期

- `audio_mgr_init()` 用 `s_inited` / `s_init_failed` 保证只真正初始化一次；
- `audio_mgr_loopback_start()` 用 `s_loop_started` 保证只建一个任务；
- 两个接口都假定在初始化上下文（单线程）调用，没有额外互斥锁；
- 初始化失败后不重试，需复位（初始化失败通常是硬件问题，重试无意义且可能泄漏）。

### 4.6 错误处理与日志

| 现象 | 日志 | 来源 |
| --- | --- | --- |
| I2C 建总线失败 | `i2c_new_master_bus failed (port=.. SDA=.. SCL=..): ...` | mdk_bsp |
| codec 无应答 | `codec not found at I2C 0x18 (SDA=7 SCL=8): ...` | mdk_bsp |
| 初始化任一步失败 | `init failed: <esp_err>` | audio_mgr |
| codec 参数设置失败 | `codec setting failed: <int>`（告警） | audio_mgr |
| 回环读写失败 | `loopback io failed (xN)`（限频） | audio_mgr |
| 成功 | `I2S0 ready: ...` / `audio ready: ... Hz, vol=.., mic_gain=.. dB` / `loopback: mic -> speaker` | audio_mgr |

---

## 5. 配置项与依赖

### 5.1 mdk_bsp Kconfig（`Component config → MDK 板级支持包`）

| 配置项 | 默认 | 说明 |
| --- | --- | --- |
| `MDK_BSP_AUDIO_I2C_PORT` | 0 | codec 控制 I2C 端口（0～1） |
| `MDK_BSP_AUDIO_I2C_SDA` | 7 | I2C SDA GPIO |
| `MDK_BSP_AUDIO_I2C_SCL` | 8 | I2C SCL GPIO |
| `MDK_BSP_AUDIO_CODEC_ADDR` | 0x18 | ES8311 7 位地址（不要填 0x30） |
| `MDK_BSP_AUDIO_I2S_PORT` | 0 | I2S 端口（0～2） |
| `MDK_BSP_AUDIO_I2S_MCLK` | 13 | MCLK |
| `MDK_BSP_AUDIO_I2S_BCLK` | 12 | BCLK |
| `MDK_BSP_AUDIO_I2S_WS` | 10 | WS(LRCK) |
| `MDK_BSP_AUDIO_I2S_DOUT` | 9 | P4 → codec |
| `MDK_BSP_AUDIO_I2S_DIN` | 11 | codec → P4 |
| `MDK_BSP_AUDIO_PA_GPIO` | 53 | 功放使能（-1 = 无） |
| `MDK_BSP_AUDIO_PA_ACTIVE_HIGH` | y | PA 高电平使能 |
| `MDK_BSP_AUDIO_SAMPLE_RATE` | 16000 | 默认采样率(Hz) |

### 5.2 audio_mgr Kconfig（`Component config → 音频管理(audio_mgr)`）

| 配置项 | 默认 | 说明 |
| --- | --- | --- |
| `AUDIO_MGR_VOLUME` | 100 | 输出音量 0～100（ES8311 播放音量，100 为 0 dB） |
| `AUDIO_MGR_MIC_GAIN_DB` | 42 | 麦克风增益 0～42 dB（驱动就近取档；过大削顶/噪声大就调小） |
| `AUDIO_MGR_LOOPBACK_TEST` | n | 开机进入回环测试模式（`audio_mgr_init()` 成功后自动启动回环任务） |

> 实测本板默认 60 / 24 dB 回环声音很小，默认已调整为 100 / 42 dB；按板子实际喇叭调。

### 5.3 组件依赖

| 组件 | 依赖 | 说明 |
| --- | --- | --- |
| `mdk_bsp` | `esp_driver_i2c`、`esp_driver_gpio`（PRIV_REQUIRES） | 仅 I2C 总线与 PA；不依赖 esp_codec_dev |
| `audio_mgr` | `mdk_bsp`、`esp_driver_i2s`（PRIV_REQUIRES）；`espressif/esp_codec_dev ~1.5.0`（`idf_component.yml`） | 实际解析版本见 `dependencies.lock`（当前 1.5.11） |

---

## 6. 启动集成与文件清单

### 6.1 app_main 启动顺序

```
nvs_flash_init → bsp_board_init → bsp_print_info → app_cfg_init
  → atcmd_start → audio_mgr_init()（失败只 ESP_LOGE，不阻塞）
  → wifi_mgr_init/start → 创建 app_main_task
```

若 `CONFIG_AUDIO_MGR_LOOPBACK_TEST=y`，`audio_mgr_init()` 末尾自动调用
`audio_mgr_loopback_start()`；回环在独立任务运行，不阻塞后续 Wi-Fi 初始化。

### 6.2 文件清单

| 文件 | 说明 |
| --- | --- |
| `components/mdk_bsp/include/bsp/audio.h` | 板级音频资源接口（板级唯一出口） |
| `components/mdk_bsp/src/audio.c` | I2C 总线、codec 探测、PA 使能 |
| `components/mdk_bsp/Kconfig` | 音频引脚/地址/默认采样率配置项 |
| `components/mdk_bsp/CMakeLists.txt` | 加入 `audio.c` 与 `esp_driver_i2c/gpio` |
| `components/audio_mgr/include/audio_mgr/audio_mgr.h` | 对外 API（2 个函数） |
| `components/audio_mgr/src/audio_mgr.c` | I2S 通道、ES8311、PA 时序、回环任务 |
| `components/audio_mgr/Kconfig` | 音量、麦克风增益、回环测试模式 |
| `components/audio_mgr/idf_component.yml` | 声明 `espressif/esp_codec_dev ~1.5.0` |
| `components/audio_mgr/CMakeLists.txt` | `SRCS src/audio_mgr.c`，`PRIV_REQUIRES mdk_bsp esp_driver_i2s` |
| `main/app_main.c` | 在 `atcmd_start()` 后调用 `audio_mgr_init()` |
| `dependencies.lock` | 锁定 esp_codec_dev 版本（入库） |
| `docs/audio_module.md` | 本文档 |

---

## 7. 可靠性与安全

### 7.1 故障处理矩阵

| 场景 | 检测 | 处理 | 对外表现 |
| --- | --- | --- | --- |
| I2C 总线创建失败 | `i2c_new_master_bus` 返回错误 | 打错误日志返回 NULL | `audio_mgr_init()` 返回错误，系统继续启动 |
| codec 不在线/地址错/焊接虚焊 | `i2c_master_probe` 无 ACK | 打错误日志（含 SDA/SCL）返回 `ESP_ERR_NOT_FOUND` | 同上，`AT+INFO?` 等其它功能正常 |
| I2S 初始化/使能失败 | `i2s_*` 返回错误 | 返回错误 | 同上 |
| codec 设备创建失败 | `esp_codec_dev_new` 返回 NULL | 返回 `ESP_FAIL` | 同上 |
| 打开 codec 失败 | `esp_codec_dev_open` 返回非 0 | 返回 `ESP_FAIL` | 同上 |
| 音量/增益设置失败 | 返回非 0 | 仅 `ESP_LOGW`，继续 | 功能可用，声音可能为默认值 |
| PA 使能失败 | `gpio_config/set_level` 返回错误 | 返回错误 | 初始化失败 |
| 回环运行中 I2S 读/写失败 | `esp_codec_dev_read/write` 返回非 0 | 计数限频打日志，退避 100 ms 重试 | 自动恢复；持续失败会周期告警 |
| 初始化后再次调用 init | `s_inited` 为真 | 直接返回 `ESP_OK` | 幂等 |
| 初始化失败后再次调用 init | `s_init_failed` 为真 | 返回 `ESP_ERR_INVALID_STATE` | 不重复分配、不泄漏 |
| 未初始化就启动回环 | `s_inited` 为假 | 返回 `ESP_ERR_INVALID_STATE` | — |
| 回环任务重复启动 | `s_loop_started` 为真 | 直接返回 `ESP_OK` | — |

### 7.2 注意事项

- **I2C 总线唯一**：音频与触摸/显示共用总线时必须都走 `bsp_audio_i2c_bus()`（或由 BSP 统一
  提供），不要在别处再 `i2c_new_master_bus()` 同一端口；
- **MCLK/BCLK 一致性**：I2S 的 `mclk_multiple`（256）与 ES8311 的 `mclk_div`（256）必须一致，
  否则变调；codec 采样率由 `esp_codec_dev_open()` 的 `sample_info` 同时驱动两侧重配；
- **参数校验**：Kconfig 的 GPIO 范围已限制；`codec_i2c_addr` 为 7 位地址，驱动层左移一位；
- **不做外部输入**：音频没有 AT/网络入口，不存在输入校验面；后续若加文件播放需自行校验；
- **依赖版本**：`espressif/esp_codec_dev` 通过 manifest 引入，`dependencies.lock` 入库，
  禁止手改 `managed_components/`；升级时重新验证本模块验收项。

---

## 8. 测试与验收

### 8.1 构建与交付验收

- `idf.py reconfigure && idf.py build` 通过，无新增警告；
- `idf.py size`：当前 `ESP32-P4-MDK.bin ≈ 0xc3a20`（≈ 799 KB，4 MB app 分区余量 81%）；
- `clang-format` 检查通过；`main/app_main.c` 只做装配；
- 本文档、`components/audio_mgr/README.md`、`CHANGELOG.md` 与实现保持一致。

### 8.2 上电验证（正常路径）

上电日志顺序（时间戳为示例，2026-12-17 在 ESP32-P4 rev v3.2 / 16 MB Flash / 32 MB PSRAM 板实测）：

```
I (690) mdk_bsp_audio: I2C0 ready: SDA=7 SCL=8
I (691) mdk_bsp_audio: codec found at I2C 0x18
W (695) i2s_common: the rx channel on I2S0 is switched from master to slave for full-duplex mode
I (701) audio_mgr: I2S0 ready: MCLK=13 BCLK=12 WS=10 DOUT=9 DIN=11, 16000 Hz
I (713) ES8311: Work in Slave mode
I (721) ES8311: Work in Slave mode
I (724) I2S_IF: STD: TX, data_bit: 16, slot_bit: 16, ws_width: 16, slot_mode: STEREO, slot_mask: 0x3
I (733) I2S_IF: STD: TX, sample_rate_hz: 16000, mclk_multiple: 256, clk_src: 0
I (754) Adev_Codec: Open codec device OK
I (766) I2S_IF: STD: RX, sample_rate_hz: 16000, mclk_multiple: 256, clk_src: 0
I (786) Adev_Codec: Open codec device OK
I (792) audio_mgr: audio ready: 16000 Hz, vol=100, mic_gain=42 dB
I (792) audio_mgr: loopback: mic -> speaker     # 仅 CONFIG_AUDIO_MGR_LOOPBACK_TEST=y
```

判据：无 `init failed` / `codec not found` / `loopback io failed`；回环日志出现即进入回环。

### 8.3 回环功能验收（麦克风 → 扬声器）

1. `idf.py menuconfig` 打开 `AUDIO_MGR_LOOPBACK_TEST`（或应用里调 `audio_mgr_loopback_start()`）；
2. 编译烧写，等出现 `loopback: mic -> speaker`；
3. 对麦克风说话/敲击 → 喇叭应能听到自己的声音（本机实测：默认 60/24 dB 时声音很小，
   调到 100/42 dB 后正常出声）。

判据：

- 说话/敲击能听到对应声音，无持续杂音、无破音；
- 长时间运行无 `loopback io failed` 告警；
- 若无声：先查麦克风是否装配（`no_dac_ref` 已保证右声道不混 DAC 音，之前自检左声道
  RMS≈24 说明麦克风侧一度无信号）、量 PA 使能电平、PA 输入波形；声音小：调大
  `AUDIO_MGR_MIC_GAIN_DB` / `AUDIO_MGR_VOLUME`（已是最大档时只能查硬件）。

### 8.4 时钟验证（示波器 / 逻辑分析仪）

16 kHz 下：`MCLK = 4.096 MHz`、`BCLK = 512 kHz`、`WS = 16 kHz`（误差 < 1%，MCLK/BCLK = 8）。
换采样率时改 `MDK_BSP_AUDIO_SAMPLE_RATE` 后重测（48 kHz → 12.288 MHz / 1.536 MHz / 48 kHz）。

### 8.5 已知正常现象（无需处理）

- `W i2s_common: the rx channel on I2S0 is switched from master to slave for full-duplex mode`；
- `I (v8I (691) atcmd: AT channel ready ...` 等前缀粘连：`atcmd_start()` 切 UART 驱动时的
  既有日志交错，与音频无关；
- ESP-Hosted 的 `Version mismatch: Host [2.13.0] > Co-proc [0.0.0]` 等告警：Wi-Fi 侧
  既有问题（C6 从机固件版本未上报），不影响音频。

### 8.6 回归清单（改代码后逐项过）

1. `idf.py reconfigure && idf.py build` 无新警告；
2. 日志顺序与 8.2 一致；
3. `AUDIO_MGR_LOOPBACK_TEST=y` 下回环有声、无 IO 告警；
4. 拔掉/改错 codec 地址（如 `0x19`）时日志出现 `codec not found`，其余功能正常启动；
5. 修改 GPIO 引脚（Kconfig）后无需改代码即可生效。

---

## 9. 实施阶段

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| P1 | mdk_bsp 音频板级资源（引脚 Kconfig、I2C 总线、codec 探测、PA）；audio_mgr 的 I2S + ES8311 初始化 | 已完成 |
| P2 | 回环任务（麦克风 → 扬声器）、开机回环测试模式；上板验证出声 | 已完成（实测出声，增益调至 100/42 dB） |
| P3 | 精简产品化：去 AT/测试音/统计，统一初始化与错误处理，文档、README、CHANGELOG | 已完成 |
| 后续 | 音频业务（放音/录音/WAV）、音量持久化到 `app_cfg`、音量运行期 API、PDM/多麦、语音前端 | 待需求 |

---

## 10. 已知限制与后续

- 只有回环，没有录音落盘与放音接口；
- 音量/麦克风增益只能通过 Kconfig 编译期设定，运行期不可调、不持久化；
- 采样率固定 16 kHz（改 `MDK_BSP_AUDIO_SAMPLE_RATE` 需重新验证 ES8311 分频）；
- 无 stop/close，回环任务常驻到复位；
- 只支持模拟麦（`digital_mic = false`），未验证 PDM 麦；
- 未内置 I2S 数字环回自测；
- `audio_mgr` 无独立任务同步/状态查询，后续加多业务消费者时再补。

---

## 11. 参考资料

- [Waveshare ESP32-P4-Platform — 12_I2SCodec 例程](https://github.com/waveshareteam/ESP32-P4-Platform/tree/main/examples/esp-idf/12_I2SCodec)
- [espressif/esp_codec_dev 组件](https://components.espressif.com/components/espressif/esp_codec_dev)
- ESP-IDF I2S 驱动：`components/esp_driver_i2s/include/driver/i2s_std.h`
- 本工程：[docs/project-structure.md](project-structure.md)、[docs/wifi_module.md](wifi_module.md)

## 文档版本

| 版本 | 日期 | 说明 |
| --- | --- | --- |
| v2.0 | 2026-12-19 | 按模块开发文档规范重写：架构/组件/配置/可靠性/测试验收/实施阶段全量对齐当前实现 |
| v1.4 | 2026-12-17 | 代码整理（产品化）：统一初始化流程与错误处理、回环任务日志限频、精简宏定义 |
| v1.3 | 2026-12-17 | 回环改为任务永久运行；默认音量/麦克风增益调到最大档 |
| v1.2 | 2026-12-17 | 精简：只保留初始化 + 麦克风→扬声器回环与开机回环自检 |
| v1.1 | 2026-12-17 | 去掉 AT 命令与 atcmd 依赖，改为纯组件 API + 可选开机自检 |
| v1.0 | 2026-12-17 | 初版：自研三段式架构 |
