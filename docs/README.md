# 文档索引

工程约定：**每个模块都要有一份开发文档**，文件名为 `docs/<模块>_module.md`，
内容至少覆盖：背景与硬件前提、总体架构、组件设计、配置项与依赖、启动集成与文件清单、
可靠性与安全、测试与验收、实施阶段、已知限制、参考资料、文档版本。

| 文档 | 内容 |
| --- | --- |
| [project-structure.md](project-structure.md) | 工程结构总览：每个文件的含义、构建链路、分层规则、排错手册 |
| [wifi_module.md](wifi_module.md) | Wi-Fi 模块：ESP-Hosted、app_cfg、wifi_mgr、AT 命令、测试验收 |
| [audio_module.md](audio_module.md) | 音频模块：mdk_bsp 板级资源、audio_mgr（ES8311 + I2S）、回环测试、验收 |

新增模块时的清单：

1. 在 `docs/` 下新增 `<模块>_module.md`（按上述章节模板，对齐 `audio_module.md` / `wifi_module.md`）；
2. 在本索引登记；
3. 在根 `README.md` 的模块列表里加一行；
4. 同步 `CHANGELOG.md` 与组件 `README.md`。
