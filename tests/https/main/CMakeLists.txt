idf_component_register(SRCS "main.c" "handshake.c" "../../../src/utils/httpsCredentials.c"
                       PRIV_INCLUDE_DIRS "../../../src/utils"
                       PRIV_REQUIRES app_update esp_event esp_hw_support esp_https_server
                                     esp_netif esp_system esp_timer esp_wifi identity_storage mbedtls)
