#include <stdio.h>

#include "esp_chip_info.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "sdkconfig.h"
#include "handshake.h"

#if !defined(OBS_ARDUINO_HTTPS_PROBE) && ESP_IDF_VERSION_MAJOR >= 6 && (CONFIG_ESP32_REV_MIN_FULL != 100 || defined(CONFIG_SPIRAM))
#error "The HTTPS test app requires ESP32 minimum revision v1.0 and disabled PSRAM"
#endif

#if defined(OBS_ARDUINO_HTTPS_PROBE) || ESP_IDF_VERSION_MAJOR < 6
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

#ifdef OBS_TLS_PERSISTENCE_PROBE
void run_persistence_test(void);
#endif

#if defined(OBS_ARDUINO_HTTPS_PROBE) || ESP_IDF_VERSION_MAJOR < 6
static void probe_task(void *arg)
{
    (void)arg;
#ifdef OBS_TLS_PERSISTENCE_PROBE
    run_persistence_test();
#else
    run_handshake_test();
#endif
    vTaskDelete(NULL);
}
#endif

void app_main(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
#if ESP_IDF_VERSION_MAJOR >= 5
    const unsigned revision = chip.revision;
#else
    const unsigned revision = chip.full_revision;
#endif
    // Print probe results even on SDKs compiled with error-only logging.
#if !defined(OBS_ARDUINO_HTTPS_PROBE) && ESP_IDF_VERSION_MAJOR >= 6
    printf("obs_https_test: ESP-IDF %s, ESP32 revision v%u.%u, PSRAM disabled\n",
           esp_get_idf_version(), revision / 100U, revision % 100U);
#else
    printf("obs_https_test: ESP-IDF %s, ESP32 revision v%u.%u, PSRAM heap: %zu bytes\n",
           esp_get_idf_version(), revision / 100U, revision % 100U,
           heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
#endif

    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    printf("obs_https_test: Running partition: %s (subtype 0x%02x at 0x%06lx)\n",
           running->label, running->subtype, (unsigned long)running->address);
    if (boot != NULL) {
        printf("obs_https_test: Configured boot partition: %s (subtype 0x%02x at 0x%06lx)\n",
               boot->label, boot->subtype, (unsigned long)boot->address);
    }
    if (boot == NULL || boot->address != running->address ||
        running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 || running->address != 0x10000) {
        ESP_LOGE("obs_https_test", "Expected running and configured OBS ota_0");
        return;
    }
#if !defined(OBS_ARDUINO_HTTPS_PROBE) && ESP_IDF_VERSION_MAJOR >= 6
    run_handshake_test();
#else
    // Let each probe decide whether to initialize NVS. Use the same crypto
    // stack budget as the standalone IDF test.
    if (xTaskCreate(probe_task, "obs_tls_test", 8192, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE("obs_https_test", "Could not create HTTPS probe task");
    }
#endif
}
