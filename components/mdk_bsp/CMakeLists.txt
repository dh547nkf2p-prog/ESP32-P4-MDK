idf_component_register(SRCS "src/board.c" "src/audio.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES spi_flash esp_app_format esp_driver_i2c esp_driver_gpio)
