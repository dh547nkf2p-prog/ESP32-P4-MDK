# ESP32-P4 空工程

基于 ESP-IDF v6.1.1 的最小可编译工程，用于开发板检查与后续功能开发。

## 环境
- ESP-IDF v6.1.1
- 目标芯片：esp32p4

## 怎么运行
idf.py set-target esp32p4
idf.py build
idf.py -p COM5 flash monitor

## 目录说明
- main/     应用代码（app_main 入口）
- build/    编译产物（不入库）
- sdkconfig 本地配置（不入库，团队固定配置请用 sdkconfig.defaults）
