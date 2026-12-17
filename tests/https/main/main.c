#include "esp_chip_info.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "sdkconfig.h"

#if CONFIG_ESP32_REV_MIN_FULL != 100 || defined(CONFIG_SPIRAM)
#error "The HTTPS test app requires ESP32 minimum revision v1.0 and disabled PSRAM"
#endif

#if !CONFIG_ESP_HTTPS_SERVER_ENABLE || !CONFIG_MBEDTLS_X509_CRT_WRITE_C || \
    !CONFIG_MBEDTLS_X509_CRT_PARSE_C || !CONFIG_MBEDTLS_PK_WRITE_C || \
    !CONFIG_MBEDTLS_PK_PARSE_C || !CONFIG_MBEDTLS_ECP_DP_SECP256R1_ENABLED || \
    !CONFIG_MBEDTLS_ECDSA_C || !CONFIG_MBEDTLS_SHA256_C || !CONFIG_MBEDTLS_RSA_C
#error "Missing HTTPS or certificate support required by the migration test app"
#endif

void run_handshake_test(void);

void app_main(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    ESP_LOGI("obs_https_test", "ESP-IDF %s, ESP32 revision v%u.%u, PSRAM disabled",
             esp_get_idf_version(), chip.revision / 100U, chip.revision % 100U);

    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    ESP_LOGI("obs_https_test", "Running partition: %s (subtype 0x%02x at 0x%06lx)",
             running->label, running->subtype, (unsigned long)running->address);
    if (boot != NULL) {
        ESP_LOGI("obs_https_test", "Configured boot partition: %s (subtype 0x%02x at 0x%06lx)",
                 boot->label, boot->subtype, (unsigned long)boot->address);
    }
    if (boot == NULL || boot->address != running->address ||
        running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 || running->address != 0x10000) {
        ESP_LOGE("obs_https_test", "Expected running and configured OBS ota_0");
        return;
    }
    run_handshake_test();
}
