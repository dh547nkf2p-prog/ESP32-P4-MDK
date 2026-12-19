# 更新日志

## v0.2.0

- 新增音频模块：`mdk_bsp` 增加板级音频资源（引脚 Kconfig、共享 I2C 总线、codec 探测、PA 使能）；新增 `audio_mgr` 组件（ES8311 + I2S 初始化、麦克风→扬声器回环、可选开机回环测试模式）。
- 引入乐鑫官方组件 `espressif/esp_codec_dev`（`~1.5.0`，解析为 1.5.11），`dependencies.lock` 同步更新。
- 新增 `docs/audio_module.md`（架构与回环验证步骤）。
- 文档规范化：`docs/audio_module.md` 按模块开发文档规范补全（架构/组件/配置/可靠性/测试验收/实施阶段），新增 `docs/README.md` 文档索引与“每个模块一份开发文档”约定。

## v0.1.0

- 按乐鑫 ESP-IDF 官方工程规范重建项目结构：`main/` 只做装配，业务代码进 `components/`。
- 新增板级支持包组件 `components/mdk_bsp`（esp-bsp 风格，含 Kconfig 与组件清单）。
- 新增 16 MB Flash 分区表 `partitions.csv`（factory + A/B OTA + 数据分区）。
- `sdkconfig.defaults` 固化为团队基线配置；`sdkconfig`、`managed_components/`、`build/` 不入库。
- 加入 `.clang-format`、`.editorconfig`，统一代码风格。
