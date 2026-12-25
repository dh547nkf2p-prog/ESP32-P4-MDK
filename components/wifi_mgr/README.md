# wifi_mgr

ESP32-P4 的 Wi-Fi STA 管理。Wi-Fi 硬件是板载 ESP32-C6，经 ESP-Hosted（SDIO）提供，
上层用标准 `esp_wifi` API（`esp_wifi_remote`）。

## 职责

- 初始化 esp_netif / 默认事件循环 / esp_wifi（`WIFI_STORAGE_RAM`，只用 syscfg 存配置）
- 从 syscfg 读配置，开机自动连接；配置热更新（`apply_config`，不重启）
- STA 状态机 + 事件（`WIFI_MGR_EVENT_*`）
- 断线指数退避重连：base → ×2 → 上限，±jitter；成功（GOT_IP）清零
- 扫描（`wifi_mgr_scan`）
- 向 atcmd 注册 10 条 AT 命令 + 状态 URC

## 对外接口

`include/wifi_mgr/wifi_mgr.h`：
`wifi_mgr_init` / `start` / `stop` / `apply_config` / `connect` / `disconnect` /
`scan` / `get_status` / `state_name`

## 状态机

UNINIT → IDLE → STARTING → CONNECTING → CONNECTED → ONLINE
                              ↘ STA_DISCONNECTED → RECONNECT_WAIT → CONNECTING
STOPPED / ERROR

## AT 命令

`AT+WIFI?`、`AT+WIFI=<ssid>,<key>`、`AT+WIFICFG?`、`AT+WIFIEN=<0|1>`、`AT+WIFIEN?`、
`AT+WIFICONN`、`AT+WIFIDISCONN`、`AT+WIFISCAN[=<秒>]`、`AT+WIFIRESET`、
`AT+WIFISTAT?`、`AT+WIFIMAC?`
错误：`+WIFI: ERR=<code>,<text>`（1001~1009，见设计文档 §5.4）

## 目录
wifi_mgr/ 
├── CMakeLists.txt 
├── Kconfig 
├── idf_component.yml 
├── include/wifi_mgr/wifi_mgr.h 
├── src/wifi_mgr.c # 初始化 / worker / 状态机 / 重连 / 扫描 / 对外 API 
├── src/wifi_mgr_at.h # 私有 
├── src/wifi_mgr_at.c # AT 命令 + URC 
└── README.md