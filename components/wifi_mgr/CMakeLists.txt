idf_component_register(SRCS "src/wifi_mgr.c" "src/wifi_mgr_at.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_wifi esp_netif esp_event syscfg atcmd
                       PRIV_REQUIRES esp_common nvs_flash)
