# ESP32-P4-MDK 工程说明文档

> 适用范围：ESP32-P4-MDK 工程（ESP-IDF v6.1.1 / 目标芯片 esp32p4 / Flash 16 MB）
> 文档定位：解释工程里**每个文件是干什么的、为什么在那儿、怎么改**，以及团队协作必须守住的规则。

## 目录

1. [工程总览](#1-工程总览)
2. [构建入口](#2-构建入口)
3. [配置体系：sdkconfig 三层与 Kconfig 家族](#3-配置体系sdkconfig-三层与-kconfig-家族)
4. [分区表](#4-分区表)
5. [main：应用装配层](#5-main应用装配层)
6. [components：自研组件](#6-components自研组件)
7. [依赖管理与第三方组件](#7-依赖管理与第三方组件)
8. [构建产物](#8-构建产物)
9. [支撑目录与工程文件](#9-支撑目录与工程文件)
10. [一次 idf.py build 发生了什么](#10-一次-idfpy-build-发生了什么)
11. [分层与依赖规则](#11-分层与依赖规则)
12. [新增组件的标准步骤](#12-新增组件的标准步骤)
13. [入库策略](#13-入库策略)
14. [常用命令速查](#14-常用命令速查)
15. [常见问题排错](#15-常见问题排错)
16. [版本与发布约定](#16-版本与发布约定)
17. [附录：本工程的重建记录](#17-附录本工程的重建记录)

---

## 1. 工程总览

```
ESP32-P4-MDK/
├── CMakeLists.txt            工程构建入口：加载 IDF 构建系统 + 定义工程名
├── sdkconfig.defaults        团队基线配置（入库）
├── sdkconfig                 本地最终配置（不入库，自动生成）
├── partitions.csv            16 MB Flash 分区表
├── dependencies.lock         第三方组件版本锁定（入库）
├── main/                     应用装配层（app_main 入口）
│   ├── CMakeLists.txt
│   ├── app_main.c
│   ├── Kconfig.projbuild     工程级配置项（顶层菜单）
│   └── idf_component.yml     应用依赖清单
├── components/               自研组件（构建系统自动扫描）
│   └── mdk_bsp/              板级支持包
│       ├── CMakeLists.txt
│       ├── Kconfig
│       ├── idf_component.yml
│       ├── include/bsp/board.h
│       ├── src/board.c
│       └── README.md
├── managed_components/       组件管理器下载目录（不入库，按需生成）
├── bootloader_components/    编进 bootloader 的组件（当前未使用）
├── build/                    编译产物（不入库）
├── assets/                   原始设计资源：图片、字体、UI 工程
├── docs/                     工程文档
├── tools/                    配套脚本：烧写、资源转换、发布
├── .vscode/settings.json     团队共享 IDE 配置
├── .clang-format             代码风格
├── .editorconfig             跨编辑器一致性
├── .gitignore                版本控制排除规则
├── CHANGELOG.md              变更记录
└── README.md                 新人五分钟上手
```

一句话概括：**`main` 负责装配、`components` 承载实现、`sdkconfig.defaults` + `partitions.csv` + `dependencies.lock` 定义产品形态、其余目录负责协作与交付。**

## 2. 构建入口

```cmake
cmake_minimum_required(VERSION 3.22)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)   # 加载整套 IDF 构建系统
project(ESP32-P4-MDK)                               # 工程名 = 产物名
```

| 要素 | 含义 |
| --- | --- |
| `cmake_minimum_required(VERSION 3.22)` | IDF 6.x 要求的最低 CMake 版本 |
| `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` | 组件扫描、Kconfig 生成、分区表、链接脚本、烧写参数全部由这个文件引入；IDF 版本由 `IDF_PATH` 环境变量决定 |
| `project(ESP32-P4-MDK)` | 定义工程名，同时决定 `build/ESP32-P4-MDK.elf` / `.bin` / `.map` 的名字；也可写成 `project(ESP32-P4-MDK VERSION 0.1.0)` 固定固件版本 |

**约定**：这里只放工程级设置（如 `EXTRA_COMPONENT_DIRS`、工程版本号），任何业务代码和业务配置都不写在这里。

> `EXTRA_COMPONENT_DIRS` 本工程不使用：根目录的 `components/` 会被自动扫描，多一层路径只会让“组件到底从哪来的”变模糊。

## 3. 配置体系：sdkconfig 三层与 Kconfig 家族

### 3.1 三个文件的关系

| 文件 | 性质 | 是否入库 | 说明 |
| --- | --- | --- | --- |
| `Kconfig` / `Kconfig.projbuild` | **声明**（哪里有哪些配置项） | 是 | 分散在各组件和 `main/` 里，属于源码 |
| `sdkconfig.defaults` | **默认值**（团队基线） | 是 | 只有你显式写下的项，几十行 |
| `sdkconfig` | **最终快照**（求值结果） | 否 | 全部配置项展开，约 100 KB，`build/config/sdkconfig.h` 由它派生 |

配置合并顺序（后者覆盖前者，**已存在的 `sdkconfig` 优先级最高**）：

```
Kconfig 声明的默认值
  → sdkconfig.defaults
  → sdkconfig.defaults.esp32p4            （按芯片的默认值，本工程暂未使用）
  → sdkconfig                             （本地最终值，menuconfig 改的就是它）
  → sdkconfig.h                           （生成给 C 代码的宏）
```

由此得到两条实践经验：

1. **改 `sdkconfig.defaults` 不一定生效**——如果该项已在 `sdkconfig` 里有值，defaults 不覆盖它。要么 `idf.py menuconfig` 手动改，要么删掉 `sdkconfig` 让它重新生成。
2. **`sdkconfig` 不要入库**——它会因为某个人开了一次 debug 日志而在 diff 里炸出几百行，掩盖真正的代码改动。

### 3.2 Kconfig 与 Kconfig.projbuild 的区别

| 文件 | 配置项出现在 menuconfig 的位置 | 本工程用途 |
| --- | --- | --- |
| `components/<x>/Kconfig` | `Component config → <组件名>` 子菜单内 | 组件自己的可配置项，例如 `MDK_BSP_BOARD_NAME` |
| `main/Kconfig.projbuild` | **顶层菜单**（与 `Component config` 同级） | 工程/产品级配置，例如 `MDK 应用配置` 下的任务栈大小、优先级 |

配置项 `config MDK_APP_TASK_STACK_SIZE` 会在 `sdkconfig.h` 里变成宏 `CONFIG_MDK_APP_TASK_STACK_SIZE`，代码里直接 `#if` / 直接使用。

> 另有 `sdkconfig.rename`：把旧配置名映射到新名，用于重命名配置项时兼容老工程。本工程目前没有历史包袱，未使用。

### 3.3 当前基线配置

当前 `sdkconfig.defaults` 的实际内容：

```
CONFIG_IDF_TARGET="esp32p4"                         目标芯片
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y                   模组 Flash 容量
CONFIG_PARTITION_TABLE_CUSTOM=y                     启用自定义分区表
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
```

## 4. 分区表

`partitions.csv` 定义 Flash 的逻辑布局，是**产品存储定义**，不是编译期临时设置。

| 字段 | 含义 |
| --- | --- |
| Name | 分区名，代码里用 `esp_partition_find_first()` 按名字查找 |
| Type | `app`（可执行）/ `data`（数据） |
| SubType | app: `factory` `ota_0` `ota_1`；data: `nvs` `ota`(otadata) `phy` `spiffs` `fat` … |
| Offset | 起始偏移；留空则由工具按 4 KB 对齐顺序分配（app 分区要求 0x10000 对齐） |
| Size | 大小，4 KB 对齐 |
| Flags | 加密等标记，一般不填 |

本工程的 16 MB 布局：

| 分区 | 偏移 | 大小 | 作用 |
| --- | --- | --- | --- |
| `nvs` | 0x9000 | 0x6000 | 键值存储：配置、校准、用户参数 |
| `otadata` | 0xf000 | 0x2000 | OTA 状态：记录当前从哪个槽启动 |
| `phy_init` | 0x11000 | 0x1000 | 射频校准数据 |
| `factory` | 0x20000 | 4 MB | 出厂固件（`idf.py flash` 的落点） |
| `ota_0` | 0x420000 | 4 MB | 升级槽 A |
| `ota_1` | 0x820000 | 4 MB | 升级槽 B |
| `storage` | 0xC20000 | 3.875 MB | 文件系统（当前声明为 spiffs，可改 fatfs） |

两条硬性约束：

1. **app 分区必须 0x10000 对齐**（否则 bootloader 拒绝启动）；
2. **改了分区表必须擦片**：`idf.py erase-flash flash`，否则残留的 `otadata` / `nvs` 数据会让设备从错误槽位启动。

## 5. main：应用装配层

`main` 是 IDF 约定的特殊组件名（可通过 `COMPONENT_DIRS` 改名，不建议），负责提供 `app_main()`。

| 文件 | 含义 |
| --- | --- |
| `CMakeLists.txt` | `idf_component_register(SRCS "app_main.c" INCLUDE_DIRS ".")` |
| `app_main.c` | 只做：初始化 → 装配 → 起任务 → 返回。FreeRTOS 下 `app_main` 返回是正常的，主循环活在创建的任务里 |
| `Kconfig.projbuild` | 工程级配置：应用主任务栈大小、优先级 |
| `idf_component.yml` | 应用依赖清单（当前只有 `idf: ">=6.1"`） |

**判断标准**：如果一段代码“换个产品还要用”，它就不属于 `main`；`main` 里的代码应控制在 150 行以内。

## 6. components：自研组件

根目录 `components/` 下的每个子目录都是一个组件，各自编译成静态库 `lib<name>.a`，最后由工程链接。

以 `mdk_bsp` 为例：

| 文件 | 含义 |
| --- | --- |
| `CMakeLists.txt` | `idf_component_register(SRCS "src/board.c" INCLUDE_DIRS "include" PRIV_REQUIRES spi_flash esp_app_format)` |
| `Kconfig` | 组件独立菜单：板型名称、是否启动时打印板级信息 |
| `idf_component.yml` | 组件元数据：版本、描述、依赖。有了它，组件才可能被别的工程复用 |
| `include/bsp/board.h` | **唯一对外接口**。多一层 `bsp/` 是为了引用写法为 `#include "bsp/board.h"`，与其他组件的 `board.h` 不冲突 |
| `src/board.c` | 私有实现，外部不可见（`src/` 不在 `INCLUDE_DIRS` 里） |
| `README.md` | 组件职责与扩展方法 |

`idf_component_register` 常用参数：

| 参数 | 作用 |
| --- | --- |
| `SRCS` | 源文件列表（相对组件目录） |
| `INCLUDE_DIRS` | **公共**头文件目录，会传递给依赖本组件的组件 |
| `PRIV_INCLUDE_DIRS` | 私有头文件目录，仅本组件内部可用 |
| `REQUIRES` | **公共**依赖（头文件对使用者可见，会传递） |
| `PRIV_REQUIRES` | **私有**依赖（只在 `.c` 中使用，不传递）。`mdk_bsp` 用 `spi_flash` 拿 `esp_flash.h`、用 `esp_app_format` 拿 `esp_app_desc.h`，都属于这一类 |
| `EMBED_FILES` / `EMBED_TXTFILES` | 把二进制/文本嵌进固件，生成 `_binary_xxx_start` 符号 |
| `LDFRAGMENTS` | 链接脚本片段（自定义段放置） |
| `WHOLE_ARCHIVE` | 强制整库链接（注册表式组件才需要） |

**组件的判定标准**：能独立说清职责、能被别的工程复用、有明确对外接口的一坨代码。反之，只被一处调用的小工具函数，留在调用方内部即可。

## 7. 依赖管理与第三方组件

| 路径/文件 | 含义 | 入库 |
| --- | --- | --- |
| `idf_component.yml` | 组件清单：声明依赖、版本范围、目标芯片限制。项目级依赖写在 `main/idf_component.yml` | 是 |
| `dependencies.lock` | 实际解析结果的锁文件：IDF 版本、target、每个依赖的确切版本、`manifest_hash` | **是** |
| `managed_components/` | 组件管理器下载第三方组件的目录，**禁止手改**（要改就复制进 `components/`） | 否 |

引入一个第三方组件的完整流程：

```yaml
# main/idf_component.yml
dependencies:
  idf: ">=6.1"
  espressif/esp_lvgl_port: "^2.4.0"
  lvgl/lvgl: "~9.2.0"
```

```powershell
idf.py reconfigure     # 触发下载，生成/更新 dependencies.lock 与 managed_components/
git add dependencies.lock main/idf_component.yml
```

规则：

- 版本写范围（`^1.2.0` / `~1.2.0`）或精确版本，**不写 `*`**；
- **禁止**把第三方源码手工拷进 `components/`（除非要做深度定制，那时应当改名并写清 patch 说明）；
- `dependencies.lock` 必须入库，否则 CI 与同事拿到的版本组合可能不同。

## 8. 构建产物

`build/` 整体不入库，但里面几个文件值得知道：

| 文件 | 用途 |
| --- | --- |
| `ESP32-P4-MDK.elf` / `.bin` / `.map` | 可执行文件 / 烧写镜像 / 内存分布（查段大小、谁把 flash 吃掉了） |
| `bootloader/bootloader.bin` | 二级引导程序，偏移 0x0 |
| `partition_table/partition-table.bin` | 分区表，偏移 0x8000 |
| `ota_data_initial.bin` | otadata 初始内容，偏移 0xf000 |
| `flasher_args.json` / `flash_args` | 烧写参数（被 `idf.py flash` 与 esptool 使用） |
| `compile_commands.json` | 每条编译命令，IDE 的跳转与补全靠它 |
| `config/sdkconfig.h` | 由 `sdkconfig` 派生的 C 宏头文件 |
| `project_description.json` | 本次构建的完整元数据（组件列表、版本、路径），排错时很有用 |

`idf.py fullclean` 会清空这个目录；只改 CMakeLists 时用 `idf.py reconfigure` 更快。

## 9. 支撑目录与工程文件

| 路径 | 含义 |
| --- | --- |
| `docs/` | 本文件所在地：规则、硬件连接表、协议说明 |
| `assets/` | 原始设计资源（PNG/TTF/UI 工程）。与固件分离，转换产物进 `build/`，避免大二进制污染 git 历史 |
| `tools/` | 配套脚本：`flash.ps1`（一键编译烧写）、`assets_gen.py`（资源转换）、`release.ps1`（发布打包）。约定产物只写 `build/` 或 `dist/` |
| `.vscode/settings.json` | IDF 安装路径、目标芯片、`compile_commands.json` 位置（决定能否 Ctrl+点击跳进 IDF 源码） |
| `.clang-format` | 代码风格：Google 风格 + IDF 调整（4 空格、120 列、左置指针）。`clang-format -i <file>` |
| `.editorconfig` | UTF-8、LF、末尾换行、去行尾空格；C/H 4 空格，yml/json/md 2 空格 |
| `.gitignore` | 排除 `build/`、`sdkconfig`、`managed_components/`；未列出的即“必须入库” |
| `CHANGELOG.md` | 版本变更记录，发版前更新 |
| `README.md` | 环境、命令、结构速览、约定摘要 |

## 10. 一次 idf.py build 发生了什么

```
idf.py build
 ├─ 1. CMake 配置：载入 project.cmake
 ├─ 2. 组件枚举：main/ + components/ + $IDF_PATH/components/ + managed_components/
 ├─ 3. 组件管理器：读各 idf_component.yml → 解析依赖 → 写 dependencies.lock
 ├─ 4. Kconfig 求值：IDF Kconfig + 各组件 Kconfig + Kconfig.projbuild + sdkconfig.defaults
 │       → 写 sdkconfig（完整快照）→ 生成 build/config/sdkconfig.h
 ├─ 5. 各组件独立编译成 lib<component>.a（头文件可见性由 INCLUDE_DIRS/REQUIRES 决定）
 ├─ 6. 链接：拼上 IDF 组件的库 → ESP32-P4-MDK.elf（内存布局来自 soc/esp32p4 链接脚本）
 ├─ 7. 后处理：读 partitions.csv → partition-table.bin；esptool 生成 ESP32-P4-MDK.bin
 └─ 8. 生成 flasher_args.json / flash_args，供 idf.py flash 使用
```

排错时按这条链路定位：**“找不到头文件”是第 5 步**，**“配置没生效”是第 4 步**，**“版本不对”是第 3 步**，**“烧进去不启动”是第 7 步（分区表/对齐）**。

## 11. 分层与依赖规则

```
main                    应用装配：初始化、起任务、拼装组件
  ↓
业务组件（app_core / net / ui …）   状态机、协议、界面；只调用下层接口
  ↓
mdk_bsp                 板级支持包：唯一直接操作 GPIO / I2C / SPI / DSI 的地方
  ↓
ESP-IDF 组件            esp_driver_*、esp_lcd、esp_netif、nvs_flash …
```

规则：

1. **单向依赖**：上层可以引用下层，下层永远不引用上层。`mdk_bsp` 里出现 `#include "app_core/xxx.h"` 就是设计错误。
2. **只走公开头**：跨组件引用只能 `#include "<component>/xxx.h"`（即 `INCLUDE_DIRS` 里的内容），不得引用对方 `src/` 下的私有头。
3. **跨组件通信**用 `esp_event` 事件循环或回调注册，不用全局变量。
4. **硬件只在一处**：GPIO 号、I2C 地址这类东西只出现在 `mdk_bsp`，其他组件拿不到也不该知道。
5. **纯逻辑与硬件解耦**：协议编解码、状态机、校验算法尽量写成不依赖 IDF API 的代码，可在 PC 上直接单测。

## 12. 新增组件的标准步骤

以增加网络组件 `net` 为例：

```powershell
mkdir components\net\src, components\net\include\net
```

```cmake
# components/net/CMakeLists.txt
idf_component_register(SRCS "src/net.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_netif nvs_flash)
```

```c
// components/net/include/net/net.h
#pragma once
#include "esp_err.h"

esp_err_t net_start(const char *ssid, const char *password);
```

```
# components/net/Kconfig
menu "MDK 网络"
    config MDK_NET_RETRY_COUNT
        int "重连次数"
        default 5
endmenu
```

```yaml
# components/net/idf_component.yml
version: "0.1.0"
description: 网络连接管理（Wi-Fi 配网、重连、状态事件）
dependencies:
  idf: ">=6.1"
```

最后：

```powershell
idf.py reconfigure     # 让构建系统重新扫描组件
idf.py build
```

命名与接口规范：

- 目录与文件名用 `snake_case`，**不用**中文、空格、连字符、大写（`ESP32-P4-MDK.c` 这种命名在 CMake 与 shell 里容易出问题，已改为 `app_main.c`）；
- 对外函数加组件前缀：`bsp_board_init`、`net_start`、`ui_screen_show`；
- 每个组件必须有自己的 `README.md`，写清职责与对外接口。

## 13. 入库策略

| 必须入库 | 不入库（`.gitignore`） |
| --- | --- |
| `CMakeLists.txt`、源码、`Kconfig`、`idf_component.yml` | `build/` |
| `sdkconfig.defaults` | `sdkconfig`、`sdkconfig.old` |
| `partitions.csv` | `managed_components/` |
| `dependencies.lock` | `.vscode/c_cpp_properties.json`、`compile_commands.json` |
| `docs/`、`tools/`、`assets/` | `__pycache__/`、`*.pyc` |
| `.vscode/settings.json`、`.clang-format`、`.editorconfig` | `*.swp`、`.DS_Store`、`Thumbs.db` |

判断口径：**“同一份代码在别人机器上编译出来应当一致”的东西必须入库；“我这台机器的临时状态”不入库。**

## 14. 常用命令速查

```powershell
# 激活环境（EIM 安装布局，export.ps1 在此环境不可用）
. 'E:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1'

idf.py set-target esp32p4        # 仅首次或切换芯片
idf.py reconfigure               # 重新扫描组件 / 应用 sdkconfig.defaults 的新项
idf.py build                     # 编译
idf.py -p COM5 flash monitor     # 烧写 + 查看日志
idf.py erase-flash               # 擦整片（改分区表后必须）
idf.py menuconfig                # 改配置（只影响本地 sdkconfig）
idf.py size                      # 固件总体积
idf.py size-components           # 按组件拆分体积，找“谁最占地方”
idf.py partition-table           # 打印当前分区表
idf.py fullclean                 # 清空 build/
```

烧写偏移参考（新分区表下）：

```
0x0      bootloader.bin
0x8000   partition-table.bin
0xf000   ota_data_initial.bin
0x20000  ESP32-P4-MDK.bin
```

## 15. 常见问题排错

| 现象 | 原因与处理 |
| --- | --- |
| 改了 `sdkconfig.defaults` 但配置没变 | 该项已存在于 `sdkconfig`，defaults 不会覆盖。删 `sdkconfig` 重新生成，或 `menuconfig` 手动改 |
| 编译报 `includes xxx.h, provided by YYY component, but YYY is not in the requirements list` | 在组件 `CMakeLists.txt` 补 `REQUIRES`（对外暴露）或 `PRIV_REQUIRES`（仅内部用）。本工程 `mdk_bsp` 就是这样补上 `spi_flash`、`esp_app_format` 的 |
| 改了 `partitions.csv` 后设备不启动 / 从旧固件启动 | 分区表变了必须 `idf.py erase-flash flash`，清掉残留的 otadata |
| 新组件没被编译 | 目录结构不对（缺 `CMakeLists.txt`）或没在 `components/` 下。`idf.py reconfigure` 后看 CMake 输出的 `Components:` 列表 |
| 组件重名，行为却像 IDF 原生组件 | 优先级：项目 `components/` > `EXTRA_COMPONENT_DIRS` > `managed_components/` > `$IDF_PATH/components/`。同名时高优先级生效 |
| IDE 无法跳转到 IDF 源码 | 确认 `build/compile_commands.json` 存在，且 `.vscode/settings.json` 里 `C_Cpp.default.compileCommands` 指向它 |
| `export.ps1` 报找不到 python 虚拟环境 | 本机是 EIM 安装布局（工具在 `E:\Espressif`），用 `E:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1` 激活 |
| 固件体积告警 | `idf.py size-components` 找大头；大资源改走 `storage` 分区而不是塞进 app |

## 16. 版本与发布约定

- **固件版本**：`project(ESP32-P4-MDK VERSION x.y.z)` 或 git tag 派生，改动前先确认版本号来源统一；
- **分支**：`main` 始终可发布；功能在 `feature/*`；修复在 `fix/*`；
- **发布**：打 tag `vX.Y.Z`，更新 `CHANGELOG.md`，用 `tools/release.ps1` 汇总 app bin / bootloader / 分区表 / 烧写说明；
- **OTA**：分区表已预留 `ota_0` / `ota_1` 双槽，启用 OTA 时在 `main/idf_component.yml` 引入 `esp_https_ota` 相关依赖并开启 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`。

## 17. 附录：本工程的重建记录

本次从“ESP-IDF 空工程”迁移为产品化结构，变更清单：

| 变更 | 说明 |
| --- | --- |
| `main/ESP32-P4-MDK.c` → `main/app_main.c` | 文件名改为 `snake_case`；`app_main` 由空函数改为“初始化 → 打印板级信息 → 起应用任务” |
| 新增 `main/Kconfig.projbuild` | 应用主任务栈大小、优先级可配 |
| 新增 `main/idf_component.yml` | 声明 `idf: ">=6.1"`，为后续第三方依赖留入口 |
| 新增 `components/mdk_bsp` | esp-bsp 风格的板级支持包（接口 / 私有实现 / Kconfig / 清单 / README） |
| 新增 `partitions.csv` 并启用 | factory + A/B OTA + storage，16 MB 布局 |
| `sdkconfig.defaults` 重写 | 目标芯片、16 MB Flash、自定义分区表 |
| `.gitignore` 重写 | 明确忽略 `build/`、`sdkconfig`、`managed_components/`，改为入库 `.vscode/settings.json` |
| 新增 `.clang-format`、`.editorconfig` | 统一代码风格与文件格式 |
| 新增 `docs/`、`tools/`、`assets/`、`CHANGELOG.md` | 文档、脚本、资源、变更记录 |
| 编译验证 | `idf.py build` 通过：app 0x2e8e0（≈183 KB），最小 app 分区 4 MB，占用 5% |
