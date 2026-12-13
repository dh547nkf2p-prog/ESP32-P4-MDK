# mdk_bsp

ESP32-P4-MDK 的板级支持包（BSP），遵循乐鑫 `esp-bsp` 的组件约定。

## 职责

- 板级引脚定义、电源与时钟初始化、板载外设（显示、触摸、按键、传感器、音频 codec）初始化。
- 是工程中**唯一**直接操作板级硬件的地方；上层业务只使用 `include/bsp/board.h` 暴露的接口。

## 目录约定

```
mdk_bsp/
├── CMakeLists.txt
├── Kconfig              # 组件配置项（menuconfig 中可见）
├── idf_component.yml    # 组件元数据与依赖
├── include/bsp/board.h  # 唯一对外头文件
├── src/                 # 私有实现，外部不得 include
└── README.md
```

## 新增板型的做法

1. 在 `Kconfig` 中增加板型 choice（例如 `CONFIG_MDK_BSP_BOARD_EV`）。
2. 在 `src/` 下按板型拆文件（`board_<name>.c`），用条件编译选择。
3. 不要复制整个工程去做第二块板：一套代码、多个 Kconfig 分支，是乐鑫推荐的维护方式。
