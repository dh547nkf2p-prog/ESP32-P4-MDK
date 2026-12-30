# ESP32-P4-MDK 音频模块设计文档

> 适用范围：ESP32-P4-MDK（ESP-IDF v6.1.1 / 目标芯片 esp32p4 / Flash 16 MB）
> 硬件前提：板载 ES8311 音频 codec（U8）+ NS4150B 功放（U9），I2C 控制 + I2S 数据
> 文档状态：设计基线，代码实现前以本文为准

## 目录

1. [背景与目标](#1-背景与目标)
2. [总体架构](#2-总体架构)
3. [ES8311 codec 驱动（I2C 控制面）](#3-es8311-codec-驱动i2c-控制面)
4. [audio_mgr 音频管理（I2S 数据面）](#4-audio_mgr-音频管理i2s-数据面)
5. [AT 命令](#5-at-命令)
6. [配置项与依赖](#6-配置项与依赖)
7. [启动集成与文件清单](#7-启动集成与文件清单)
8. [可靠性与安全](#8-可靠性与安全)
9. [测试与验收](#9-测试与验收)
10. [实施阶段](#10-实施阶段)
11. [参考资料](#11-参考资料)

---

## 1. 背景与目标

### 1.1 硬件前提

ESP32-P4 没有内置音频模拟接口（没有 ADC 采麦克风、也没有 DAC 推喇叭），
必须外挂一颗音频 codec。板载：

- **U8 = ES8311**：单声道 24-bit 音频 codec（I2C 控制 + I2S 数据）
- **U9 = NS4150B**：功放（PA），CTRL 脚由 GPIO53 控制（GPIO53 → R52 0R → PA_CTRL）
- **MIC1**：板载麦克风

引脚（来自原理图 `ESP32-P4-Module-DEV-KIT.pdf`）：

I2C（控制面，共享总线）：

| 信号 | 网名 | ESP32-P4 |
| --- | --- | --- |
| SDA | ESP_I2C_SDA | GPIO7 |
| SCL | ESP_I2C_SCL | GPIO8 |

I2S（数据面，ESP32-P4 作 master）：

| ES8311 引脚 | 网名 | ESP32-P4 GPIO | ESP32-P4 侧方向 |
| --- | --- | --- | --- |
| 2 MCLK | I2S_MCLK | GPIO13 | 输出（MCLK）|
| 6 SCLK | I2S_SCLK | GPIO12 | 输出（BCLK）|
| 8 LRCK | I2S_LRCK | GPIO10 | 输出（WS/LRCK）|
| 7 ASDOUT | I2S_ASDOUT | GPIO11 | 输入（I2S DIN，录音）|
| 9 DSDIN | I2S_DSDIN | GPIO9 | 输出（I2S DOUT，播放）|

其它：

| 功能 | 连接 | GPIO |
| --- | --- | --- |
| 功放使能 | PA_CTRL → NS4150B CTRL（pin1） | GPIO53 |
| 喇叭 | ES8311 OUTP/OUTN → RC 滤波 → PA_INL± → NS4150B → PA_OUTL± → J1 | — |
| 麦克风 | MIC1 → MIC_P / MIC_N → ES8311 MIC1P(18) / MIC1N(17) | — |
| 供电 | ES8311：ESP_3V3；NS4150B：VCC_5V | — |

关键约束：

- ES8311 的 I2C **7-bit 地址 0x18**（8-bit 写 0x30）；CE 脚(pin20) 经 R56 10K 下拉。
- I2C 总线是**共享的**（其它外设也用 ESP_I2C_SCL/SDA），新建 bus 时不要重复初始化
  同一组 GPIO；总线上已有 R49/R50 2.2K 上拉。
- **方向别接反**：ESP32-P4 的 I2S **DOUT → ES8311 DSDIN（GPIO9）**；
  ESP32-P4 的 I2S **DIN ← ES8311 ASDOUT（GPIO11）**。
- 板上 codec 是 **ES8311**，不是 ES8388 —— 两者寄存器完全不同，切勿套用 ES8388 驱动。

### 1.2 功能范围

本期（Phase 1）：

- ES8311 I2C 驱动：寄存器读写、上电初始化（时钟 / 数据格式 / 通路 / 增益 / 音量）
- I2S 双向数据通道（ESP32-P4 master，16 kHz / 16 bit / 单声道）
- 采集任务（mic → 内存）与播放任务（内存 → 喇叭），组成实时环回（loopback）
- 音量 / 静音控制、功放使能控制
- 状态查询与环回启停（对外接口 + 可选 AT 命令）

本期不做，预留扩展：

- 录音存 Flash / SD 卡，播放 WAV / MP3 文件
- 语音识别、回声消除（AEC）、降噪
- 蓝牙音频、Wi-Fi 音频流（对讲 / 流媒体）
- 多采样率自动切换（先固定 16 kHz）

### 1.3 参考实现

- ESP-ADF ES8311 驱动（`es8311.c`）：初始化序列、时钟分频、音量
- 组件 `espressif/esp_codec_dev`（内含 es8311 驱动，可对照寄存器配置）
- ESP-IDF 例程 `examples/peripherals/i2s/i2s_basic`（i2s std 模式、全双工）
- ESP-IDF 新 I2C master 驱动：`i2c_new_master_bus` / `i2c_master_transmit` /
  `i2c_master_transmit_receive` / `i2c_master_probe`

---

## 2. 总体架构

### 2.1 分层结构

```
                        main（应用装配层）
                          │
                       audio_mgr
                    ┌─────┴─────┐
                    ▼           ▼
              audio_codec    audio_i2s
              (ES8311, I2C)  (I2S 通道 + 任务)
                    │           │
                    ▼           ▼
            esp_driver_i2c   esp_driver_i2s
                    │           │
                 ES8311 ◄───────┘   ── OUTP/OUTN ─► NS4150B ─► 喇叭
                   ▲
                 MIC1
```

依赖方向保持单向：

```
main → audio_mgr → audio_codec / audio_i2s → ESP-IDF
main → mdk_bsp（音频引脚常量、功放使能）
```

### 2.2 组件职责

| 组件 | 职责 | 主要依赖 |
| --- | --- | --- |
| `components/audio` | 音频管理：ES8311 驱动、I2S 通道、采集/播放任务、环回、音量、对外 API | `esp_driver_i2c`、`esp_driver_i2s`、`mdk_bsp`、`atcmd`（可选） |
| `components/mdk_bsp` | 板级引脚常量（音频）、`bsp_audio_pa_set()` 功放使能 | ESP-IDF 驱动 |
| `components/atcmd` | AT 命令通道（已具备） | — |
| `main` | 初始化与装配 | 上述组件 |

音频引脚常量放 `mdk_bsp/include/bsp/board.h`（板级知识集中在一处），audio 组件引用。

---

## 3. ES8311 codec 驱动（I2C 控制面）

### 3.1 I2C 设备

- 新建 i2c master bus：SCL=GPIO8、SDA=GPIO7，100 kHz
- 设备地址：7-bit `0x18`（用 `i2c_master_probe()` 确认）
- 写寄存器：`i2c_master_transmit(dev, [reg, val], 2, timeout)`
- 读寄存器：`i2c_master_transmit_receive(dev, &reg, 1, &val, 1, timeout)`

### 3.2 初始化序列（要点）

按 ES8311 手册 / es8311.c：

1. 软复位（寄存器 0x00）
2. 时钟：MCLK 来源选择 + 分频系数（由 MCLK 与 fs 计算）
3. 数据格式：标准 I2S（Philips），16 bit
4. ADC 通路：MIC1P/MIC1N 差分输入，PGA 增益
5. DAC 通路：输出到 OUTP/OUTN
6. 音量：DAC 数字音量；unmute
7. 上电完成（power up）

> 具体寄存器地址与取值照 es8311.c 的初始化序列填写，不在本文重复。

### 3.3 时钟与采样率

- fs = 16000 Hz（先固定）
- MCLK = 256 × fs = 4.096 MHz（由 ESP32-P4 I2S 输出到 GPIO13）
- BCLK = fs × 16 bit × 2 声道 = 512 kHz
- ES8311 内部按 MCLK/fs 设分频（es8311.c 里有系数表）

### 3.4 对外接口

```c
esp_err_t audio_codec_init(void);                            /* I2C + 复位 + 初始化 */
esp_err_t audio_codec_set_volume(uint8_t vol);               /* 0~100 */
esp_err_t audio_codec_set_mute(bool mute);
esp_err_t audio_codec_write_reg(uint8_t reg, uint8_t val);   /* 调试用 */
esp_err_t audio_codec_read_reg(uint8_t reg, uint8_t *val);   /* 调试用 */
```

---

## 4. audio_mgr 音频管理（I2S 数据面）

### 4.1 I2S 通道

- 控制器：I2S0（暂定；P4 有多个 I2S，可按需换）
- 角色：ESP32-P4 = **master**（产生 MCLK / BCLK / WS）
- 模式：std（Philips）；16 bit；fs = 16 kHz；单声道
- 引脚：mclk=GPIO13、bclk=GPIO12、ws=GPIO10、dout=GPIO9、din=GPIO11
- 全双工：`i2s_new_channel(..., &tx_handle, &rx_handle)` 一个 controller 同时拿 TX/RX
- DMA：`dma_desc_num = 6`、`dma_frame_num = 240`（≈ 15 ms 一块）

### 4.2 任务与缓冲

```
        ┌────────────┐   i2s_channel_read    ┌──────────────┐
        │  RX task   │ ────────────────────► │ stream buffer │
        │ (mic 采集) │                       │  (ring, 4 KB) │
        └────────────┘                       └──────────────┘
                                                     │
        ┌────────────┐   i2s_channel_write   ◄───────┘
        │  TX task   │
        │ (播放)     │
        └────────────┘
```

- RX task：`i2s_channel_read(rx, buf, sizeof(buf), &n, portMAX_DELAY)` → `xStreamBufferSend`
- TX task：`xStreamBufferReceive` → `i2s_channel_write(tx, buf, n, &w, portMAX_DELAY)`
- stream buffer ≈ 4096 字节（16k × 16bit mono = 32 B/ms → ≈128 ms）：
  太小会断音，太大延迟高
- 任务优先级 5~6，栈 2048~4096
- 环回开关：`audio_mgr_loopback_start()/stop()`，任务常驻、用标志控制

### 4.3 启动 / 停止流程

1. `audio_mgr_init()`：mdk_bsp（PA 关）→ I2C bus → ES8311 初始化 → I2S 通道 init → enable
2. `audio_mgr_loopback_start()`：PA 使能（GPIO53 拉高）→ 启动 RX / TX 任务
3. `audio_mgr_loopback_stop()`：停任务 → PA 关

### 4.4 对外接口

```c
esp_err_t audio_mgr_init(void);
esp_err_t audio_mgr_set_volume(uint8_t vol);      /* 0~100 */
esp_err_t audio_mgr_loopback_start(void);
esp_err_t audio_mgr_loopback_stop(void);
esp_err_t audio_mgr_deinit(void);
bool      audio_mgr_is_running(void);
```

---

## 5. AT 命令

沿用 atcmd 通道（可选，先做核心 loopback，命令后续再加）：

| 命令 | 模式 | 说明 |
| --- | --- | --- |
| `AT+AUDIO?` | 查询 | 状态：`CODEC=OK`、`LOOPBACK=0/1`、`VOL=…` |
| `AT+AUDIOVOL=<0-100>` / `AT+AUDIOVOL?` | 设置/查询 | 音量 |
| `AT+AUDIOLOOP=<0\|1>` | 执行 | 开/关环回 |
| `AT+AUDIOMUTE=<0\|1>` | 执行 | 静音 |

错误码（`+AUDIO: ERR=<code>,<text>`）：

| 码 | 名称 |
| --- | --- |
| 1101 | INVALID_ARG |
| 1102 | NOT_READY |
| 1103 | CODEC_ERR |
| 1104 | BUSY |

---

## 6. 配置项与依赖

### 6.1 Kconfig 规划

| 配置项 | 类型 | 默认 | 说明 |
| --- | --- | --- | --- |
| `AUDIO_ENABLE` | bool | y | 启用音频模块 |
| `AUDIO_SAMPLE_RATE` | int | 16000 | 采样率（Hz）|
| `AUDIO_I2S_NUM` | int | 0 | 使用的 I2S 控制器 |
| `AUDIO_TASK_PRIO` | int | 5 | RX/TX 任务优先级 |
| `AUDIO_TASK_STACK` | int | 4096 | 任务栈（字节）|
| `AUDIO_BUF_BYTES` | int | 4096 | 环回缓冲大小（字节）|

引脚不进 Kconfig：板级固定，放 `mdk_bsp/include/bsp/board.h`。

### 6.2 组件依赖

- `esp_driver_i2c`、`esp_driver_i2s`（ESP-IDF 自带）
- `mdk_bsp`、`atcmd`、`esp_common` 等

---

## 7. 启动集成与文件清单

### 7.1 app_main 启动顺序

接在现有 `nvs_flash_init → bsp → syscfg_init → atcmd_start → wifi_mgr_init/start` 之后：

```c
    audio_mgr_init();                       /* I2C + ES8311 初始化 + I2S 通道 */
    audio_mgr_loopback_start();             /* 或由 AT 命令触发 */
```

### 7.2 新增 / 修改文件

```
components/audio/
├── CMakeLists.txt
├── Kconfig
├── README.md
├── include/audio/audio.h
└── src/
    ├── audio_codec.c      # ES8311 I2C 驱动
    ├── audio_codec.h      # 私有
    ├── audio_i2s.c        # I2S 通道
    ├── audio_i2s.h        # 私有
    └── audio_mgr.c        # 对外 API / 任务 / 环回
```

修改：

| 文件 | 变更 |
| --- | --- |
| `components/mdk_bsp/include/bsp/board.h` | 音频引脚宏 + `bsp_audio_pa_set(bool)` |
| `components/mdk_bsp/src/board.c` | 实现 `bsp_audio_pa_set()`（GPIO53）|
| `main/app_main.c` | 增加 audio_mgr 初始化装配 |
| `docs/audio-design.md` | 本文 |

---

## 8. 可靠性与安全

### 8.1 故障处理矩阵

| 场景 | 检测方式 | 处理策略 | 对外表现 |
| --- | --- | --- | --- |
| I2C 无应答（0x18 扫不到）| `i2c_master_probe` 失败 | 记日志，`audio_mgr_init` 返回错误 | AT 返回 NOT_READY |
| ES8311 写寄存器失败 | i2c 返回错误 | 记日志，初始化失败返回 | AT 返回 1103 CODEC_ERR |
| I2S 读超时 | `i2s_channel_read` 返回错误 | 记日志、重试 / 停任务 | — |
| 环回缓冲溢出 | `xStreamBufferSend` 返回 0 | 丢最旧数据（覆盖）| — |
| 功放未使能（无声）| 检查 GPIO53 | `loopback_start` 里置高 | — |
| 采样率不匹配 | 固定 16 kHz 常量 | 本期不做动态切换 | — |

### 8.2 设计注意

- 音频数据不写日志，日志只记状态
- 必须先把**功放 GPIO53 拉高**，否则"配好了没声音"
- I2S 任务要处理 read/write 的返回值与超时，避免挂死
- I2C 为共享总线：只建一次 bus，多个设备挂同一个 bus 上

---

## 9. 测试与验收

### 9.1 单元测试（可选）

- ES8311 寄存器读写（HIL 更直接）
- 环回缓冲（stream buffer）单测

### 9.2 HIL 验证

- I2C：`i2c_master_probe(0x18)` 成功；写/读回一致
- I2S：发固定正弦波 → 喇叭出声
- **loopback：对麦克风说话 → 喇叭听到自己**（本期主验收）
- 音量 0 / 50 / 100 变化可听；静音生效
- `AT+AUDIOLOOP=0/1` 开关生效

### 9.3 构建与交付验收

- `idf.py build` 通过，无新增警告
- `idf.py size` 增量可接受
- `clang-format` 通过
- 更新 `README.md`、组件 `README.md`、`CHANGELOG.md`

---

## 10. 实施阶段

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| A1 | I2C 通：master bus + `probe 0x18` + 寄存器读写 | 能读写寄存器 |
| A2 | ES8311 初始化序列 | 寄存器配置正确 |
| A3 | I2S 通道（duplex、master、16k/16bit、GPIO 映射）| read/write 不报错 |
| A4 | 两个任务 + 缓冲 + loopback | 说话 → 喇叭听到 |
| A5 | 音量/静音/PA 控制、AT 命令、文档 | 全部验收项通过 |

---

## 11. 参考资料

- ES8311 Datasheet（Everest Semiconductor）
- ESP-ADF：`es8311.c` / `es8311.h`
- `espressif/esp_codec_dev` 组件（es8311 驱动）
- ESP-IDF：`examples/peripherals/i2s/i2s_basic`
- 原理图：`ESP32-P4-Module-DEV-KIT.pdf`（Codec / PA&SPEAKER&MIC 块）
- 同风格文档：[wifi-module-design.md](wifi-module-design.md)

## 文档版本

| 版本 | 日期 | 说明 |
| --- | --- | --- |
| v0.1 | 2026-12-28 | 初版：硬件引脚、ES8311 驱动、I2S 环回、AT 命令、验收 |
