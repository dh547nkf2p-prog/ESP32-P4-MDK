idf_component_register(SRCS "src/wifi_mgr.c" "src/wifi_mgr_at.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES app_cfg atcmd esp_wifi esp_netif esp_event esp_timer esp_hw_support)
