idf_component_register(SRCS "src/atcmd.c"
                        INCLUDE_DIRS "include"
                        PRIV_REQUIRES esp_driver_uart esp_app_format spi_flash)
