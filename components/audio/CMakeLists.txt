idf_component_register(SRCS "src/audio_codec.c"
 					   INCLUDE_DIRS "include"
					   PRIV_REQUIRES esp_driver_i2c mdk_bsp esp_common)