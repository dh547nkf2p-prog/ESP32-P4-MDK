idf_component_register(SRCS "src/syscfg.c" "src/syscfg_codec.c"
                       INCLUDE_DIRS "include"
					   REQUIRES esp_common
					   PRIV_REQUIRES esp_partition)