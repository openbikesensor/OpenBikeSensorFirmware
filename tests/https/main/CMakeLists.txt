idf_component_register(SRCS "main.c" "handshake.c"
                       PRIV_REQUIRES app_update esp_event esp_hw_support esp_https_server
                                     esp_netif esp_system esp_timer esp_wifi mbedtls)
