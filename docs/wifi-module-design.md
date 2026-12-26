# ESP32-P4-MDK Wi-Fi 模块设计文档

> 适用范围：ESP32-P4-MDK（ESP-IDF v6.1.1 / 目标芯片 esp32p4 / Flash 16 MB）
> 硬件前提：开发板载 ESP32-C6，通过 ESP-Hosted 为 ESP32-P4 提供 Wi-Fi
> 文档状态：设计基线，代码实现前以本文为准

## 目录

1. [背景与目标](#1-背景与目标)
2. [总体架构](#2-总体架构)
3. [syscfg 配置管理](#3-syscfg-配置管理)
4. [wifi_mgr Wi-Fi 管理](#4-wifi_mgr-wi-fi-管理)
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

ESP32-P4 没有原生 Wi-Fi 射频，必须通过 ESP-Hosted 把板载 ESP32-C6 作为
Wi-Fi 协处理器，由 `esp_wifi_remote` 对上暴露标准 `esp_wifi` 接口。

当前工程配置已具备该基础：

- `CONFIG_ESP_WIFI_REMOTE_ENABLED=y`
- `CONFIG_ESP_WIFI_REMOTE_LIBRARY_HOSTED=y`
- `CONFIG_SLAVE_IDF_TARGET_ESP32C6=y`

关键约束：

- **P4 host 组件与 C6 从机固件是一个兼容性整体**，P4 编译通过不代表可以工作；
  升级 host 组件时必须同步确认 C6 从机固件版本。
- 不盲目使用组件注册表最高版本。参考例程已针对 ESP-IDF v6.1.1 验证，按参考
  例程锁定版本范围，并把实际解析版本写入 `dependencies.lock`。

### 1.2 功能范围

本期（Phase 1）范围：

- Wi-Fi STA 连接管理：初始化、连接、断开、自动重连；
- 系统配置 `syscfg`：Wi-Fi 凭证、开关等写入 Flash，每次开机自动读取；
- AT 指令：查询状态、修改 SSID/密码、启用/关闭自动连接、连接/断开、扫描、
  恢复默认配置、查询 MAC 与详细状态；
- 状态事件与状态快照，供其他业务组件订阅/查询；
- 配置校验、掉电安全、损坏回退、故障诊断。

本期不做，预留扩展：

- SoftAP / APSTA 配网页面、蓝牙配网；
- 企业级认证（EAP）、WPS、DPP；
- 配置云端同步、配置加密（依赖 Flash 加密方案另行确定）。

> 本期仅做 STA，`sdkconfig.defaults` 关闭 SoftAP 缩减固件体积。

### 1.3 参考实现

- Waveshare ESP32-P4-Platform Wi-Fi Station 例程：
  <https://github.com/waveshareteam/ESP32-P4-Platform/tree/main/examples/esp-idf/10_wifistation>
- 该仓库目标版本为 ESP-IDF `v6.1.1`，与本工程一致。
- 例程依赖声明：

```yaml
dependencies:
  espressif/esp_wifi_remote:
    version: ">=1.6,<2.0"
  espressif/esp_hosted:
    version: ">=2.12,<3.0"
  idf:
    version: ">=6.1"
```

- 例程直接使用标准 `esp_wifi` / `esp_netif` / `esp_event` API，不需要在应用
  代码中手动初始化 ESP-Hosted 传输层；传输引脚使用 ESP-Hosted 默认的
  P4+C6 板级配置。
- 例程在 `app_main` 中先初始化 NVS（版本不匹配或空间不足时擦除重试），再初始
  化 Wi-Fi。
- 例程把 SSID/密码放在 `Kconfig.projbuild`，本工程**不采用**该方式，统一由
  `syscfg` 持久化并由 AT 指令修改。

---

## 2. 总体架构

### 2.1 分层结构

```
                        main（应用装配层）
                          │
          ┌───────────────┼────────────────┐
          ▼               ▼                ▼
        atcmd          wifi_mgr          mdk_bsp
                         │  │
                         │  └──────────► syscfg
                         │                 │
                         ▼                 ▼
              esp_wifi / esp_netif   esp_partition
                         │
                    esp_hosted（managed component）
                         │
                  板载 ESP32-C6
```

依赖方向保持单向：

```
main → wifi_mgr → syscfg / atcmd / ESP-IDF
main → atcmd
main → mdk_bsp
```

`wifi_mgr` 不直接操作板级 GPIO；与 Wi-Fi 协处理器相关的板级/传输配置走
ESP-Hosted 组件的 Kconfig 默认值，由 `sdkconfig.defaults` 固化。后续如需要控制
C6 供电或复位引脚，再在 `mdk_bsp` 中增加接口。

### 2.2 组件职责

| 组件 | 职责 | 主要依赖 |
| --- | --- | --- |
| `components/syscfg` | 系统配置结构、校验、版本迁移、Flash 持久化、默认值与恢复默认 | `esp_partition` |
| `components/wifi_mgr` | Wi-Fi 初始化、STA 状态机、重连、扫描、事件发布、状态查询、AT 命令适配 | `syscfg`、`esp_wifi`、`esp_netif`、`esp_event`、`atcmd` |
| `components/atcmd` | AT 通道、命令注册、应答输出、URC 输出、参数解析 | ESP-IDF 驱动 |
| `components/mdk_bsp` | 板级硬件初始化；未来承载 C6 供电/复位等板级控制 | ESP-IDF 驱动 |
| `main` | 初始化与装配，不堆业务逻辑 | 上述组件 |

对外头文件：

- `components/syscfg/include/syscfg/syscfg.h`
- `components/wifi_mgr/include/wifi_mgr/wifi_mgr.h`
- `components/atcmd/include/atcmd/atcmd.h`（扩展）

---

## 3. syscfg 配置管理

### 3.1 存储方案

采用**独立 Flash 分区 + A/B 双槽 + CRC32**，不直接用 NVS 存系统配置。

原因：

1. 与 Wi-Fi 驱动、系统 NVS 隔离；NVS 损坏擦除重试时不会连带丢失 Wi-Fi 配置。
2. 整条配置有统一 magic、版本、长度、序号与 CRC，可明确判断“有效 / 损坏 /
   未初始化”。
3. A/B 双槽保证写入过程掉电安全：新槽校验通过前旧槽始终有效。
4. 后续扩展配置项不受 NVS 键值和分区容量限制。

### 3.2 分区布局

在现有 `partitions.csv` 的空隙中新增：

```
syscfg, data, 0x40, 0x12000, 0x4000,
```

完整布局：

| 名称 | 类型 | 子类型 | 偏移 | 大小 | 说明 |
| --- | --- | --- | --- | --- | --- |
| `nvs` | data | nvs | 0x9000 | 0x6000 | 系统 NVS |
| `otadata` | data | ota | 0xF000 | 0x2000 | OTA 状态 |
| `phy_init` | data | phy | 0x11000 | 0x1000 | 射频校准 |
| `syscfg` | data | 0x40 | 0x12000 | 0x4000 | **新增：系统配置** |
| `factory` | app | factory | 0x20000 | 0x400000 | 出厂固件 |
| `ota_0` | app | ota_0 | 0x420000 | 0x400000 | 升级槽 A |
| `ota_1` | app | ota_1 | 0x820000 | 0x400000 | 升级槽 B |
| `storage` | data | spiffs | 0xC20000 | 0x3E0000 | 文件系统 |

说明：

- `syscfg` 位于 `phy_init` 结束（0x12000）与 `factory`（0x20000）之间的空隙，
  不移动任何现有分区；占用 16 KB，剩余 8 KB 空闲。
- 修改分区表后必须执行 `idf.py erase-flash flash`；量产后修改分区表需单独评估
  升级迁移方案。

### 3.3 记录格式

每个槽位占 4 KB（1 个扇区），存一条完整配置；两个槽位交替写入。

头部格式（小端）：

| 字段 | 大小 | 说明 |
| --- | --- | --- |
| `magic` | 4 B | 固定魔数 `SCFG` |
| `magic_inv` | 4 B | `magic` 按位取反，用于识别空片/擦除态 |
| `header_ver` | 2 B | 头部格式版本，初始为 1 |
| `schema_ver` | 2 B | 配置结构版本，初始为 1 |
| `payload_len` | 4 B | 载荷字节数，必须不超过槽位容量 |
| `seq` | 4 B | 配置序号，每次成功保存递增；按模 2^32 比较 |
| `flags` | 4 B | 保留，写入 0，读取时忽略未知位 |
| `crc32` | 4 B | 覆盖除本字段外的头部与全部载荷 |
| `payload` | 变长 | 固定长度配置结构体，按 4 字节对齐 |

槽位分配：

| 槽位 | 分区内偏移 |
| --- | --- |
| Slot A | `+0x0000`（4 KB） |
| Slot B | `+0x1000`（4 KB） |
| 预留 | `+0x2000` ~ `+0x3FFF`（8 KB，后续扩展/磨损轮换预留） |

### 3.4 开机加载流程

`syscfg_init()`：

1. 按分区标签 `syscfg` 查找分区，取得两个槽位地址与容量。
2. 读取 Slot A、Slot B，逐项校验：
   - `magic` 与 `magic_inv`；
   - `header_ver` 是否受支持；
   - `payload_len` 是否在容量范围内；
   - `crc32` 是否正确；
   - `schema_ver` 是否不高于当前固件支持版本；
   - 字段级校验（SSID 长度、密码格式、hostname 字符等）。
3. 在两个有效槽位中按 `seq` 选择最新一条；仅一个有效则使用该槽位。
4. 若选中记录的 `schema_ver` 低于当前版本，执行逐版本迁移函数，迁移成功后
   尝试回写为新版本；回写失败仅记录日志，不阻塞启动。
5. 两个槽位都无效/为空：
   - RAM 使用编译期默认配置；
   - 记录加载状态（`DEFAULTS` 或 `CORRUPT`）；
   - 不阻止系统启动。
6. 若发现某槽位 `schema_ver` **高于**当前固件支持版本（固件降级场景）：
   - RAM 使用安全默认配置；
   - 配置进入**只读安全模式**，拒绝写入，避免破坏高版本配置；
   - 记录日志，等待升级正确固件。

加载结果状态：

| 状态 | 含义 |
| --- | --- |
| `SYS_CFG_STATE_NORMAL` | 成功加载有效配置 |
| `SYS_CFG_STATE_DEFAULTS` | 两个槽位均无有效记录，使用默认值（未配置） |
| `SYS_CFG_STATE_CORRUPT` | 存在无效槽位但无可用记录，使用默认值 |
| `SYS_CFG_STATE_READ_ONLY` | 检测到更高版本配置，默认值运行并禁止写入 |

### 3.5 保存流程（事务式）

`syscfg_wifi_set()` / 其他 setter 的执行步骤：

1. 对调用方给出的**完整配置结构**做字段校验，非法直接返回错误。
2. 加互斥锁；若与当前内存配置完全一致，直接返回 `ESP_OK`，不写 Flash。
3. 在临时缓冲区序列化：计算序号（当前有效 `seq + 1`，模 2^32 比较）与 CRC32。
4. 选择**非活动槽位**作为目标槽位。
5. 擦除目标扇区 → 写入头部与载荷 → 回读逐字节比对，并再次校验 CRC。
6. 只有写入与回读全部成功，才把新的内存快照设为活动配置并切换活动槽位。
7. 任一步失败：返回 Flash 错误，**内存配置与活动槽位保持不变**。

掉电安全：写入过程中掉电只会损坏目标槽位，原活动槽位仍完整；下次开机按
`seq` 和 CRC 自动选回旧配置。

其他约定：

- 配置只在内容变化时写入，避免无意义擦写；
- 配置变更频率低，A/B 轮换足以满足寿命要求；
- 恢复默认（`syscfg_reset_defaults()`）不是简单擦除，而是写入一条新的默认
  配置记录并递增 `seq`，确保旧凭证不会因回退而被重新选中。

### 3.6 配置结构（schema v1）

配置为通用系统配置，Wi-Fi 作为其中一个 section，后续可扩展其他模块。

| 字段 | 类型 | 长度 | 默认值 | 校验规则 |
| --- | --- | --- | --- | --- |
| `wifi.enabled` | `bool` | 1 B | `false` | 为 `true` 时必须具备合法 SSID |
| `wifi.ssid` | `char[]` | 33 B | 空串 | 1~32 字节；拒绝控制字符与嵌入 NUL；允许空格、UTF-8、逗号、引号 |
| `wifi.password` | `char[]` | 65 B | 空串 | 空（开放网络）或 8~63 字节，或恰好 64 位十六进制 |
| `wifi.country_code` | `char[]` | 3 B | `"CN"`（Kconfig） | 2 位大写字母/数字，按驱动要求校验 |
| `system.hostname` | `char[]` | 33 B | `esp32p4-mdk` | 1~32 字节，合法主机名字符 |
| `reserved` | `uint8[]` | 预留 | 0 | 读取忽略，写入填 0 |

说明：

- 序列化/反序列化与结构体分开实现（`syscfg_codec.c`），便于在 PC 上做单元
  测试和故障注入；
- 结构体固定大小，`schema_ver` 负责版本演进；
- 密码不写入日志、不通过 AT 回显。

### 3.7 对外接口

```c
esp_err_t syscfg_init(void);
bool syscfg_is_ready(void);
syscfg_state_t syscfg_get_state(void);

esp_err_t syscfg_wifi_get(syscfg_wifi_t *out);
esp_err_t syscfg_wifi_set(const syscfg_wifi_t *cfg);

esp_err_t syscfg_system_get(syscfg_system_t *out);
esp_err_t syscfg_system_set(const syscfg_system_t *cfg);

esp_err_t syscfg_reset_defaults(void);
```

接口约定：

- 所有 getter 在锁内拷贝数据，返回的是快照；
- setter 以完整结构替换的方式原子提交，不暴露半更新状态；
- setter 返回成功代表已经写入 Flash 并完成回读校验；
- 未初始化调用返回 `ESP_ERR_INVALID_STATE`；只读模式返回 `ESP_ERR_NOT_SUPPORTED`；
- 线程安全，可被 AT 任务、应用任务并发调用。

---

## 4. wifi_mgr Wi-Fi 管理

### 4.1 职责

- 初始化 `esp_netif`、默认事件循环、`esp_wifi`；
- 通过 ESP-Hosted 自动建立的传输链路使用板载 C6；
- 从 `syscfg` 读取配置，开机后台自动连接，不阻塞 `app_main`；
- 维护 STA 状态机、断线重连、配置热更新；
- 通过 `esp_event` 发布状态事件，提供线程安全的状态快照查询；
- 提供扫描能力；
- 向 `atcmd` 注册 Wi-Fi 相关 AT 命令。

### 4.2 初始化与启动流程

`wifi_mgr_init()`：

1. `esp_netif_init()`；
2. `esp_event_loop_create_default()`（已存在则忽略）；
3. 创建默认 STA netif：`esp_netif_create_default_wifi_sta()`；
4. 注册 `WIFI_EVENT`、`IP_EVENT` 处理函数；
5. `esp_wifi_init()`（ESP-Hosted 自动初始化协处理器链路）；
6. `esp_wifi_set_storage(WIFI_STORAGE_RAM)`：避免 Wi-Fi 驱动把凭证再持久化到
   NVS，`syscfg` 作为唯一配置来源；
7. `esp_wifi_set_mode(WIFI_MODE_STA)`；
8. 设置认证阈值、国家码等安全参数（来自 Kconfig / syscfg）；
9. 创建 worker 任务与命令队列；
10. 若 `CONFIG_WIFI_MGR_ATCMD_ENABLE=y`，注册 Wi-Fi AT 命令。

`wifi_mgr_start()`：

1. 读取 `syscfg` 的 Wi-Fi 配置；
2. 若 `enabled == true` 且 SSID 合法：设置 STA 配置并 `esp_wifi_start()`，
   进入连接流程；
3. 否则进入 `IDLE`，等待 AT 或应用侧触发；
4. 函数异步返回，不等连接成功。

### 4.3 状态机

状态定义：

| 状态 | 含义 |
| --- | --- |
| `UNINIT` | 未初始化 |
| `IDLE` | 驱动就绪，但未配置/未启用/手动断开 |
| `STARTING` | 正在启动 Wi-Fi 驱动 |
| `CONNECTING` | 已发起连接，等待关联 |
| `CONNECTED` | 已关联 AP，等待获取 IP |
| `ONLINE` | 已获取 IP，可正常通信 |
| `RECONNECT_WAIT` | 等待退避时间后重连 |
| `STOPPED` | 显式停止 |
| `ERROR` | 初始化失败或不可恢复错误 |

主要迁移：

```
UNINIT ── init 成功 ──► IDLE
IDLE ── 启用且有配置 ──► STARTING ──► CONNECTING
CONNECTING ── STA_CONNECTED ──► CONNECTED ── GOT_IP ──► ONLINE
CONNECTING / CONNECTED / ONLINE ── STA_DISCONNECTED ──► RECONNECT_WAIT
RECONNECT_WAIT ── 退避到期 ──► CONNECTING
任意态 ── 配置变更 ──► 断开旧连接 ──► CONNECTING
任意态 ── 手动断开/禁用 ──► IDLE
初始化失败 ──► ERROR
```

### 4.4 重连策略

- 指数退避：基础间隔默认 1 s，每次翻倍，上限默认 30 s，叠加随机抖动（默认
  ±20%），避免大量设备同时重连；
- 连接成功并获取 IP 后重置退避计数；
- 默认持续重试（最大重试次数可配置为 0 = 无限）；
- 记录 `last_disconnect_reason` 与重试次数；认证失败、密码错误、AP 不存在、
  信号丢失等分类记录，采用较长退避，避免高频重试拖慢系统；
- 手动断开（`AT+WIFIDISCONN`）或禁用后停止自动重连，直到重新连接、修改配置
  或重启；
- 所有重连动作由 worker 任务执行，事件处理函数不直接发起连接，避免重复调用。

### 4.5 事件与状态

对外事件基：`WIFI_MGR_EVENT`，事件 ID：

| 事件 | 含义 |
| --- | --- |
| `WIFI_MGR_EVENT_STATE_CHANGED` | 状态机状态变化 |
| `WIFI_MGR_EVENT_CONNECTED` | 已关联 AP（尚未拿到 IP） |
| `WIFI_MGR_EVENT_GOT_IP` | 获取到 IP |
| `WIFI_MGR_EVENT_DISCONNECTED` | 断开，携带原因码与重试次数 |
| `WIFI_MGR_EVENT_SCAN_DONE` | 扫描完成 |
| `WIFI_MGR_EVENT_CONFIG_CHANGED` | 配置已变更并生效 |

状态快照 `wifi_mgr_status_t` 至少包含：

- `state`、`state_name`；
- `ssid`、`bssid`、`channel`、`rssi`；
- IP、掩码、网关、DNS；
- STA MAC；
- `last_disconnect_reason`、`retry_count`、`connected_since_ms`；
- 配置是否启用、是否已配置（provisioned）；
- 协处理器/组件初始化状态与版本信息（可获取时）。

其他组件通过 `esp_event` 订阅事件，或调用 `wifi_mgr_get_status()` 获取快照。

### 4.6 配置热更新

AT 或应用修改 Wi-Fi 配置时：

1. 校验新配置（SSID/密码/长度等）；
2. `syscfg_wifi_set()` 持久化，失败直接返回错误，旧配置继续有效；
3. 持久化成功后，将新配置异步提交给 `wifi_mgr` worker；
4. worker 断开旧连接 → 应用新 STA 配置 → 重置退避 → 重新连接；
5. 命令应答的 `OK` 表示**配置已可靠保存且重连请求已受理**，最终连接结果通过
   URC 或状态查询获知；
6. 全程无需重启。

### 4.7 扫描

- 提供扫描接口，结果字段：SSID、RSSI、信道、认证方式、BSSID；
- 同步等待式调用带超时（默认 8 s），也可通过事件返回；
- 同一时间只允许一个扫描，重复请求返回忙错误；
- 扫描结果不写 Flash、不改变当前连接配置；
- 输出前过滤控制字符，最大条数由 Kconfig 控制（默认 16）。

### 4.8 并发模型

- **所有 `esp_wifi_*` 主动操作**（`set_config` / `connect` / `disconnect` /
  `scan_start` / `start` / `stop`）只在 `wifi_mgr` worker 任务中执行；
- `WIFI_EVENT` / `IP_EVENT` 回调只更新受互斥锁保护的状态并发送消息，不阻塞、
  不做耗时 Flash 操作；
- 对外 API 线程安全，长操作以命令入队方式提交并带超时；
- AT 处理任务调用 `wifi_mgr` API 时不得持有 AT 输出锁等待长时间操作；
- 状态快照读写加锁，保证结构一致。

### 4.9 ESP-Hosted 集成与故障处理

- 依赖 `espressif/esp_wifi_remote` 与 `espressif/esp_hosted`；由 ESP-Hosted 负责
  协处理器传输初始化，符合参考例程用法；
- 启动时记录 ESP-Hosted / 协处理器版本信息（驱动能力允许时），用于现场排查
  host 组件与 C6 从机固件不匹配问题；
- 协处理器初始化失败或驱动初始化失败：
  - 不 `abort`、不阻塞 `app_main`；
  - 状态置为 `ERROR`，输出明确日志（提示检查 C6 从机固件与 host 组件版本）；
  - AT 通道仍可用，可查询状态或触发重试；
- 提供重试初始化路径，避免必须断电重启。

### 4.10 对外接口

```c
esp_err_t wifi_mgr_init(void);
esp_err_t wifi_mgr_start(void);
esp_err_t wifi_mgr_stop(void);

esp_err_t wifi_mgr_apply_config(const syscfg_wifi_t *cfg);
esp_err_t wifi_mgr_connect(void);
esp_err_t wifi_mgr_disconnect(bool suspend_auto);

esp_err_t wifi_mgr_scan(uint32_t timeout_ms, wifi_mgr_ap_info_t *out, size_t max,
                        size_t *count);
esp_err_t wifi_mgr_get_status(wifi_mgr_status_t *out);

const char *wifi_mgr_state_name(wifi_mgr_state_t state);
```

---

## 5. AT 命令

### 5.1 通用约定

- 命令通过现有 `atcmd_register()` 注册，`AT+HELP?` 自动列出；
- 参数以逗号分隔，支持双引号包裹与转义（`\"`、`\\`），以兼容含逗号、空格的
  SSID/密码；未加引号的简单参数保持兼容；`""` 表示空字符串；
- 一条命令的响应格式：
  - 0 或多行 `+WIFI: ...` 数据行；
  - 最后一行 `OK` 或 `ERROR`；
  - 失败时可在 `ERROR` 前输出 `+WIFI: ERR=<code>,<text>`；
- 异步 URC 可在任意时刻输出，格式 `+WIFI: ...`；输出统一加锁，保证整行不
  被其他任务打断；
- 密码、密钥类字段永不回显，查询配置时显示 `***`；
- 字符串参数最大长度严格校验，超长/非法直接报错。

### 5.2 命令清单

| 命令 | 模式 | 功能 | 是否写 Flash |
| --- | --- | --- | --- |
| `AT+WIFI?` | 查询 | 查询当前运行状态（状态、SSID、IP、RSSI、原因） | 否 |
| `AT+WIFI=<ssid>,<key>` | 设置 | 校验并保存凭证，触发异步重连；空 key 表示开放网络 | 是 |
| `AT+WIFICFG?` | 查询 | 查询已保存配置，密码脱敏为 `***` | 否 |
| `AT+WIFIEN=<0/1>` / `AT+WIFIEN?` | 设置/查询 | 启用或关闭自动连接 | 是 |
| `AT+WIFICONN` | 执行 | 使用已保存配置重新发起连接，解除手动断开状态 | 否 |
| `AT+WIFIDISCONN` | 执行 | 断开当前连接并暂停自动重连（不清除配置） | 否 |
| `AT+WIFISCAN[=<timeout_s>]` | 执行/设置 | 扫描附近 AP，返回结果列表 | 否 |
| `AT+WIFIRESET` | 执行 | 恢复 Wi-Fi 默认配置并断开连接 | 是 |
| `AT+WIFISTAT?` | 查询 | 查询详细状态（BSSID、信道、网关、DNS、重试次数等） | 否 |
| `AT+WIFIMAC?` | 查询 | 查询 STA MAC 地址 | 否 |

### 5.3 典型交互示例

设置凭证并重连（URC 在 `OK` 之后异步到达）：

```
AT+WIFI="office","p@ss,word"
OK
+WIFI: STATE=CONNECTING,SSID="office"
+WIFI: ONLINE,SSID="office",IP=192.168.1.23,RSSI=-51
```

查询当前状态：

```
AT+WIFI?
+WIFI: STATE=ONLINE
+WIFI: SSID="office"
+WIFI: IP=192.168.1.23
+WIFI: RSSI=-51
+WIFI: REASON=0
OK
```

查询已保存配置：

```
AT+WIFICFG?
+WIFICFG: ENABLED=1
+WIFICFG: SSID="office"
+WIFICFG: KEY=***
+WIFICFG: HOSTNAME=esp32p4-mdk
OK
```

扫描（示例格式）：

```
AT+WIFISCAN=5
+WIFISCAN: IDX=1,SSID="office",RSSI=-51,AUTH=WPA2_PSK,CH=6,BSSID=AA:BB:CC:DD:EE:FF
+WIFISCAN: IDX=2,SSID="guest",RSSI=-73,AUTH=OPEN,CH=11,BSSID=11:22:33:44:55:66
OK
```

非法参数：

```
AT+WIFI="",""
+WIFI: ERR=1002,INVALID_SSID
ERROR
```

### 5.4 错误码

`+WIFI: ERR=<code>,<text>` 中使用的错误码：

| 错误码 | 名称 | 含义 |
| --- | --- | --- |
| 1001 | `INVALID_ARG` | 参数个数或格式错误 |
| 1002 | `INVALID_SSID` | SSID 为空、超长或含非法字符 |
| 1003 | `INVALID_KEY` | 密码长度或格式非法 |
| 1004 | `NOT_CONFIGURED` | 未配置有效凭证 |
| 1005 | `SAVE_FAILED` | 写入 syscfg/Flash 失败 |
| 1006 | `BUSY` | 正在扫描或初始化中 |
| 1007 | `NOT_READY` | Wi-Fi/协处理器未就绪或初始化失败 |
| 1008 | `TIMEOUT` | 扫描等操作超时 |
| 1009 | `UNSUPPORTED` | 不支持的操作（如配置只读） |

### 5.5 atcmd 核心改造

当前 `atcmd` 组件需要以下扩展才能支撑产品级 Wi-Fi 命令：

1. **公开应答 API**：将内部 `atcmd_reply()` 等暴露到 `atcmd/atcmd.h`
   （普通行应答、OK/ERROR、带错误码应答），供其他组件注册的命令使用；
2. **URC 输出接口**：`atcmd_urc()`，供异步状态上报；
3. **输出互斥锁**：所有 UART 输出加锁，保证多任务下整行原子性；
4. **引号与转义解析**：`atcmd_split()` 支持 `"..."`、`\"`、`\\`、空参数；
   未闭合引号返回 `ERROR`；保持对原有无引号参数的兼容；
5. **注册健壮性**：提高命令表容量（当前 16），增加重名检查与参数空指针保护；
6. **错误信息能力**：支持命令返回具体错误，避免所有失败都只能输出无信息的
   `ERROR`；
7. **任务栈评估**：新增命令与扫描路径后，复核 AT 任务栈大小。

---

## 6. 配置项与依赖

### 6.1 Kconfig 规划

`components/syscfg/Kconfig`：

| 配置项 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `SYS_CFG_PARTITION_LABEL` | string | `"syscfg"` | 配置分区标签 |
| `SYS_CFG_VERIFY_READBACK` | bool | `y` | 写入后回读校验 |
| `SYS_CFG_DEFAULT_HOSTNAME` | string | `"esp32p4-mdk"` | 默认主机名 |
| `SYS_CFG_DEFAULT_COUNTRY` | string | `"CN"` | 默认国家码 |

`components/wifi_mgr/Kconfig`：

| 配置项 | 类型 | 默认值 | 说明 |
| --- | --- | --- | --- |
| `WIFI_MGR_ENABLE` | bool | `y` | 启用 Wi-Fi 管理组件 |
| `WIFI_MGR_ATCMD_ENABLE` | bool | `y` | 注册 Wi-Fi AT 命令 |
| `WIFI_MGR_URC_ENABLE` | bool | `y` | 允许异步 URC 输出 |
| `WIFI_MGR_RETRY_BASE_MS` | int | `1000` | 重连基础间隔（毫秒） |
| `WIFI_MGR_RETRY_MAX_MS` | int | `30000` | 重连最大间隔（毫秒） |
| `WIFI_MGR_RETRY_JITTER_PCT` | int | `20` | 重连抖动百分比 |
| `WIFI_MGR_MAX_RETRY` | int | `0` | 最大重试次数，0 = 无限 |
| `WIFI_MGR_SCAN_MAX_AP` | int | `16` | 扫描结果最大条数 |
| `WIFI_MGR_SCAN_TIMEOUT_MS` | int | `8000` | 扫描超时（毫秒） |
| `WIFI_MGR_TASK_STACK` | int | `4096` | worker 任务栈 |
| `WIFI_MGR_TASK_PRIO` | int | `5` | worker 任务优先级 |
| `WIFI_MGR_AUTH_THRESHOLD` | choice | `WPA2_PSK` | 最低认证阈值 |
| `WIFI_MGR_SAE_PWE` | choice | `BOTH` | WPA3 SAE 模式 |

### 6.2 sdkconfig.defaults 基线

```ini
# Wi-Fi Remote / ESP-Hosted（P4 + 板载 C6）
CONFIG_ESP_WIFI_REMOTE_ENABLED=y
CONFIG_ESP_WIFI_REMOTE_LIBRARY_HOSTED=y
CONFIG_SLAVE_IDF_TARGET_ESP32C6=y

# 本期仅 STA，关闭 SoftAP 以节省 Flash
CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n
```

说明：

- 具体 `CONFIG_ESP_HOSTED_*` 板级/传输项由 `espressif/esp_hosted` 组件默认配置
  提供，执行 `idf.py reconfigure` 后核对生成的 `sdkconfig`；
- 不要把本地 `sdkconfig` 入库；只更新 `sdkconfig.defaults`。

### 6.3 组件依赖清单

`components/wifi_mgr/idf_component.yml`：

```yaml
version: "0.1.0"
description: Wi-Fi STA 管理（配置持久化、状态机、重连、扫描、AT 接口）
dependencies:
  idf: ">=6.1"
  espressif/esp_wifi_remote: ">=1.6,<2.0"
  espressif/esp_hosted: ">=2.12,<3.0"
```

规则：

- 版本范围与参考例程保持一致，**不升级到 esp_hosted 3.x**，除非同步升级并验证
  C6 从机固件；
- `dependencies.lock` 必须入库，实际锁定版本可追溯。

---

## 7. 启动集成与文件清单

### 7.1 app_main 启动顺序

```
1. nvs_flash_init()
   - 若返回 ESP_ERR_NVS_NO_FREE_PAGES / ESP_ERR_NVS_NEW_VERSION_FOUND：
     nvs_flash_erase() 后重试一次
2. bsp_board_init()、bsp_print_info()
3. syscfg_init()                  // 加载配置（失败不阻塞启动）
4. atcmd_start()                  // 启动 AT 通道
5. wifi_mgr_init()                // 初始化 ESP-Hosted / esp_wifi / 任务 / AT 命令
   - 失败仅记录日志，不 abort
6. wifi_mgr_start()               // 读取 syscfg，后台自动连接
7. 创建应用主任务，app_main 返回
```

注意：NVS 初始化必须早于 `esp_wifi_init()`；`wifi_mgr` 初始化失败时 AT 仍可
工作，便于现场诊断。

### 7.2 新增 / 修改文件

新增：

```
components/syscfg/
├── CMakeLists.txt
├── Kconfig
├── idf_component.yml
├── README.md
├── include/syscfg/syscfg.h
└── src/
    ├── syscfg.c                 # 分区读写、双槽选择、互斥
    ├── syscfg_codec.h           # 盘上格式（私有）
    └── syscfg_codec.c           # 序列化/CRC/校验

components/wifi_mgr/
├── CMakeLists.txt
├── Kconfig
├── idf_component.yml
├── README.md
├── include/wifi_mgr/wifi_mgr.h
└── src/
    ├── wifi_mgr.c               # 初始化、worker、状态机/重连、对外 API
    ├── wifi_mgr_at.h            # AT 适配（私有）
    └── wifi_mgr_at.c            # AT 命令 + URC

test_apps/syscfg_test/           # syscfg_codec 单元测试（Unity）
├── CMakeLists.txt
└── main/
    ├── CMakeLists.txt
    ├── test_main.c
    └── test_syscfg_codec.c
```

修改：

| 文件 | 变更 |
| --- | --- |
| `components/atcmd/include/atcmd/atcmd.h` | 公开应答/URC API |
| `components/atcmd/src/atcmd.c` | 引号解析、输出锁、重名检查、容量、错误支持 |
| `main/app_main.c` | 增加 NVS、syscfg、wifi_mgr 初始化装配 |
| `partitions.csv` | 增加 `syscfg` 分区 |
| `sdkconfig.defaults` | 增加 Wi-Fi Remote/Hosted 基线项 |
| `dependencies.lock` | `idf.py reconfigure` 后更新锁定版本 |
| `README.md`、`docs/project-structure.md`、`CHANGELOG.md` | 文档与版本记录 |

### 7.3 分区表变更说明

- 开发阶段：修改 `partitions.csv` 后执行 `idf.py erase-flash flash`。
- 已出货设备：不能直接通过 OTA 改分区表，需单独设计分区迁移方案；量产前
  应确认 `syscfg` 分区大小满足长期需求。

---

## 8. 可靠性与安全

### 8.1 故障处理矩阵

| 场景 | 检测方式 | 处理策略 | 对外表现 |
| --- | --- | --- | --- |
| 无配置（空片） | 两槽无有效记录 | 使用默认值，不写入 | `IDLE`，`AT+WIFICFG?` 显示空 SSID |
| 单槽损坏 | 魔数/CRC/长度校验失败 | 使用另一有效槽位，记录警告 | 正常连接 |
| 两槽均损坏 | 两槽校验均失败 | 内存使用默认值，状态 `CORRUPT`，允许后续写入修复 | `IDLE`，日志告警 |
| 配置版本高于固件 | `schema_ver` 判断 | 只读安全模式，拒绝写入 | 写入命令返回 `UNSUPPORTED` |
| 保存中掉电 | 下次启动校验 | 新槽无效，旧槽有效，自动回退 | 使用旧配置 |
| 写入/回读失败 | Flash 返回错误或比对失败 | 不改内存/活动槽，返回错误 | AT 返回 `SAVE_FAILED` |
| 恢复默认 | `syscfg_reset_defaults()` | 写入新默认记录并递增 seq | 旧凭证无法复活 |
| NVS 初始化异常 | `nvs_flash_init()` 返回值 | 擦除重试一次；仍失败则记录并暂停 Wi-Fi | AT 仍可用 |
| 协处理器/驱动初始化失败 | `esp_wifi_init` 等返回错误 | 状态 `ERROR`，记录版本与错误日志，允许重试 | AT 返回 `NOT_READY` |
| 密码错误/认证失败 | 断开事件 reason | 记录原因、较长退避重连，不泄露密码 | URC `DISCONNECTED` |
| AP 断电/信号丢失 | 断开事件 | 指数退避重连 | 状态回退后自动恢复 |
| 扫描冲突 | 扫描状态 | 返回 `BUSY` | AT 返回 `ERR=1006` |
| AT 参数非法/未闭合引号 | 参数解析 | 返回错误，不崩溃 | `ERROR` |

### 8.2 安全要求

- 密码、密钥类字段不写日志、不出现在 URC/事件中；AT 查询统一显示 `***`；
- 所有输入严格长度校验，输出使用固定格式，避免缓冲区溢出与格式化字符串问题；
- 建议量产启用 Flash 加密 + 安全启动；当前 `syscfg` 仅做 CRC 完整性校验，
  不提供机密性，依赖 Flash 加密保护静态凭证；
- AT 通道为物理 UART，量产可考虑通过 Kconfig 关闭配置类 AT 命令或增加写保护，
  本期不实现鉴权；
- 恢复默认配置必须覆盖写入新记录，防止旧凭证被重新激活。

---

## 9. 测试与验收

### 9.1 单元测试

- `syscfg_codec`：序列化/反序列化、CRC、头部魔数反码、长度越界；
- 双槽选择：A 有效/B 无效、B 更新、序号回绕比较、两槽均损坏；
- 迁移：旧 schema → 新 schema；未来版本只读保护；
- 字段校验边界：32 字节 SSID、63/64 字符密码、开放网络、控制字符；
- AT 参数解析：引号、转义、空参数、未闭合引号、超长参数。

### 9.2 故障注入与 HIL 验证

- 破坏槽位 CRC / 魔数 / 长度，验证自动回退；
- 模拟写入中断（只写一半数据），确认旧槽仍可加载；
- 掉电重启后凭证保持；
- `AT+WIFI="ssid","key"` 后自动连接并获取 IP；
- 错误密码、AP 关闭再打开，验证退避重连与 `last_reason`；
- `AT+WIFIRESET` 后重启不再自动连接；
- 扫描结果正确、扫描期间状态查询正常；
- 含逗号/空格/引号/中文的 SSID，8~63 与 64 位十六进制密码，开放网络；
- 确认 C6 从机固件版本与 host 组件版本匹配，记录验证结果；
- 并发 AT 命令、连接中扫描、状态查询不串行错乱。

### 9.3 构建与交付验收

- `idf.py reconfigure && idf.py build` 通过，无新增警告；
- `idf.py size` 评估固件增量，确认 4 MB app 分区余量充足；
- `clang-format` 检查通过；
- 更新 `dependencies.lock`、`README.md`、`docs/project-structure.md`、
  组件 `README.md`、`CHANGELOG.md`；
- 本文档与实现保持一致。

---

## 10. 实施阶段

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| P1 | `atcmd` 核心增强；`syscfg` 组件与 `syscfg` 分区；编解码单元测试 | 单测通过，`syscfg` 读写/回退验证通过 |
| P2 | `wifi_mgr` 组件；引入 `esp_wifi_remote`/`esp_hosted`；启动集成、自动连接、重连、事件 | 编译通过，上电自动连接并获取 IP |
| P3 | Wi-Fi AT 命令、URC、扫描、状态查询、故障诊断、文档 | AT 全流程验证通过 |
| P4 | 故障注入、HIL 测试、体积评估、文档与 CHANGELOG 收尾 | 第 9 节全部验收项通过 |

---

## 11. 参考资料

- [Waveshare ESP32-P4-Platform — 10_wifistation 例程](https://github.com/waveshareteam/ESP32-P4-Platform/tree/main/examples/esp-idf/10_wifistation)
- [Waveshare ESP32-P4-Platform 文档：P4 + C6 Hosted Wi-Fi](https://github.com/waveshareteam/ESP32-P4-Platform/blob/main/docs/P4_C6_HOSTED_WIFI_ZH.md)
- [ESP-Hosted MCU](https://github.com/espressif/esp-hosted-mcu)
- 本工程：[docs/project-structure.md](project-structure.md)

## 文档版本

| 版本 | 日期 | 说明 |
| --- | --- | --- |
| v1.0 | 2026-12-14 | 初版：确定组件划分、syscfg 双槽存储、wifi_mgr 状态机、AT 命令集、配置项与测试验收方案 |
