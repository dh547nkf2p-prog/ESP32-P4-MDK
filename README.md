# ESP32-P4-MDK

基于 ESP-IDF v6.1.1 的 ESP32-P4 产品工程骨架，目录结构按乐鑫官方工程规范组织，
可从空工程逐步长出完整产品。

## 环境

- ESP-IDF v6.1.1（`IDF_PATH=E:\esp\.espressif\v6.1.1\esp-idf`）
- 工具链目录：`E:\Espressif`
- 目标芯片：esp32p4；Flash：16 MB

激活编译环境（PowerShell）：

```powershell
. 'E:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1'
```

## 常用命令

```powershell
idf.py set-target esp32p4       # 仅首次或切换芯片时执行
idf.py build                    # 编译
idf.py -p COM5 flash monitor    # 烧写并查看日志
idf.py menuconfig               # 修改配置（只影响本地 sdkconfig）
idf.py size                     # 查看固件体积构成
```

## 目录结构

```
ESP32-P4-MDK/
├── CMakeLists.txt          # 工程构建入口（只做 project()）
├── sdkconfig.defaults      # 团队基线配置（入库）
├── sdkconfig               # 本地配置（不入库）
├── partitions.csv          # 16 MB Flash 分区表（factory + A/B OTA + storage）
├── dependencies.lock       # 组件版本锁定（入库）
├── main/                   # 应用装配层：app_main 初始化 + 启动任务
│   ├── CMakeLists.txt
│   ├── app_main.c
│   ├── Kconfig.projbuild   # 应用级配置项
│   └── idf_component.yml   # 应用依赖清单
├── components/             # 自研组件
│   ├── mdk_bsp/            # 板级支持包（引脚、外设初始化）
│   └── audio_mgr/          # 音频管理（ES8311 麦克风 -> 扬声器回环）
├── managed_components/     # 组件管理器下载目录（不入库）
├── assets/                 # 原始图片/字体/UI 资源
├── docs/                   # 结构与开发约定、硬件文档
├── tools/                  # 烧写、资源转换、发布脚本
├── build/                  # 编译产物（不入库）
└── .vscode/                # 团队共享 IDE 配置
```

## 开发约定（摘要）

1. `main/` 只做初始化与装配，业务实现放 `components/`；`main` 里的代码越少越好。
2. 每个组件自包含：`include/` 对外、`src/` 私有、`Kconfig` 提供配置、`idf_component.yml` 声明依赖。
3. 分层单向依赖：`main -> 业务组件 -> mdk_bsp -> ESP-IDF`，下层不得引用上层。
4. 入库：`sdkconfig.defaults`、`partitions.csv`、`dependencies.lock`；不入库：`sdkconfig`、`managed_components/`、`build/`。
5. 第三方组件通过 `idf_component.yml` 引入，禁止手工拷源码；版本写范围，不写 `*`。

详细规则见 [docs/project-structure.md](docs/project-structure.md)（工程说明文档：每个文件的含义、构建链路、分层规则、排错手册）。

Wi-Fi 模块（ESP-Hosted / syscfg / AT 指令 / 测试验收）设计见 [docs/wifi_module.md](docs/wifi_module.md)。

音频模块（ES8311 + I2S / 回环测试 / 验证步骤）设计见 [docs/audio_module.md](docs/audio_module.md)。

模块开发文档统一放 `docs/<模块>_module.md`，索引见 [docs/README.md](docs/README.md)。
