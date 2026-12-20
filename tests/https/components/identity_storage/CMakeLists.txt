idf_component_register(SRCS "../../../../src/utils/httpsIdentityStore.cpp"
                            "../../../../src/utils/httpsSpiffsStorage.cpp"
                       PRIV_REQUIRES nvs_flash spiffs)
