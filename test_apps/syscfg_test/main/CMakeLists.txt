idf_component_register(SRCS "test_main.c" "test_syscfg_codec.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES unity syscfg
                       WHOLE_ARCHIVE)

# syscfg_codec.h 是私有头（在 syscfg/src 下），测试要直接用它 → 加个 include 路径
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../../components/syscfg/src")