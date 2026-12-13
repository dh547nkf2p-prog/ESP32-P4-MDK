# tools

工程配套脚本目录，计划放置：

- `flash.ps1` — 一键编译 + 烧写 + 监控（省去每次手打端口参数）
- `assets_gen.py` — 把 `assets/` 下的图片/字体转换成 LVGL 可用的 C 数组或 FATFS 镜像
- `release.ps1` — 生成发布包（app bin、bootloader、分区表、烧写说明）

约定：脚本产物一律输出到 `build/` 或独立的 `dist/`，不写回源码目录。
