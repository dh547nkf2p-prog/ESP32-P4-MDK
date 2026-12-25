# syscfg

系统配置管理：Wi-Fi 开关 / SSID / 密码 / 国家码 + 设备主机名。
掉电不丢地存在独立 `syscfg` 分区（A/B 双槽 + CRC32）。

## 职责

- 定义系统配置结构：`syscfg_wifi_t`、`syscfg_system_t`
- 持久化：syscfg 分区（16 KB）两个 4 KB 槽交替写；写前校验、写后回读
- 开机加载：校验 magic / 版本 / 长度 / CRC / 字段，按 seq 选最新有效记录
- 状态：NORMAL / DEFAULTS（空片）/ CORRUPT / READ_ONLY（schema 比固件新）
- 默认值来自 Kconfig（`SYS_CFG_DEFAULT_HOSTNAME` / `SYS_CFG_DEFAULT_COUNTRY`）
- `syscfg_reset_defaults()` 写一条新默认记录（不是擦除）

## 对外接口

`include/syscfg/syscfg.h`：
`syscfg_init` / `is_ready` / `get_state` / `wifi_get` / `wifi_set` /
`system_get` / `system_set` / `reset_defaults`

## 盘上格式（小端）

- 头 28 B：`magic("SCFG") / magic_inv / header_ver / schema_ver / payload_len / seq / flags / crc32`
- payload v1 136 B：`enabled, ssid[33], password[65], country_code[3], hostname[33], reserved[1]`
- CRC32 覆盖：头前 24 B + payload；槽 A=+0x0000，槽 B=+0x1000

## 目录

syscfg/ 
├── CMakeLists.txt 
├── Kconfig 
├── idf_component.yml 
├── include/syscfg/syscfg.h # 对外 
├── src/syscfg.c # 存储（双槽/seq/锁/状态） 
├── src/syscfg_codec.h # 私有：盘上格式 
├── src/syscfg_codec.c # pack/unpack/CRC/字段校验 
└── README.md

