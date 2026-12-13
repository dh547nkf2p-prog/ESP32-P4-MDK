# ESP32-P4-MDK 顶层构建脚本
#
# 只放工程级设置，业务代码一律放在 components/ 下：
#   - components/ 会被构建系统自动扫描（PROJECT_DIR/components），无需 EXTRA_COMPONENT_DIRS
#   - main/ 是特殊组件，只做初始化与装配，不做业务实现

cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ESP32-P4-MDK)
