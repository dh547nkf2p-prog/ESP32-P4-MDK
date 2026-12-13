# 更新日志

## v0.1.0

- 按乐鑫 ESP-IDF 官方工程规范重建项目结构：`main/` 只做装配，业务代码进 `components/`。
- 新增板级支持包组件 `components/mdk_bsp`（esp-bsp 风格，含 Kconfig 与组件清单）。
- 新增 16 MB Flash 分区表 `partitions.csv`（factory + A/B OTA + 数据分区）。
- `sdkconfig.defaults` 固化为团队基线配置；`sdkconfig`、`managed_components/`、`build/` 不入库。
- 加入 `.clang-format`、`.editorconfig`，统一代码风格。
