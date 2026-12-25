# 更新日志

## v0.2.0

- **atcmd**：公开 `atcmd_reply` / `atcmd_reply_ok` / `atcmd_reply_error` / `atcmd_urc`；
  整行输出锁；`atcmd_split` 支持引号/转义；命令表扩容到 32 并检查重名；行内超时 1000 ms。
- **syscfg（新增）**：独立 `syscfg` 分区（16 KB）+ A/B 双槽 + CRC32；编码/校验/双槽选择；
  开机加载、默认值回退、只读保护、`reset_defaults`。
- **wifi_mgr（新增）**：`esp_wifi_remote` + `esp_hosted`（板载 C6）；STA 状态机与事件；
  指数退避重连；配置热更新；扫描；10 条 Wi-Fi AT 命令 + URC。
- **app_main**：按 §7.1 顺序接入 `nvs_flash_init` → `syscfg_init` → `atcmd_start` →
  `wifi_mgr_init` → `wifi_mgr_start`。
- `partitions.csv` 增加 `syscfg` 分区；`sdkconfig.defaults` 增加 `ATCMD_LINE_TIMEOUT_MS=1000`；
  `dependencies.lock` 更新（esp_hosted / esp_wifi_remote 等）。

## v0.1.0

- 按乐鑫 ESP-IDF 官方工程规范重建项目结构：`main/` 只做装配，业务代码进 `components/`。
- 新增板级支持包组件 `components/mdk_bsp`（esp-bsp 风格，含 Kconfig 与组件清单）。
- 新增 16 MB Flash 分区表 `partitions.csv`（factory + A/B OTA + 数据分区）。
- `sdkconfig.defaults` 固化为团队基线配置；`sdkconfig`、`managed_components/`、`build/` 不入库。
- 加入 `.clang-format`、`.editorconfig`，统一代码风格。
