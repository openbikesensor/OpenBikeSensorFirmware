#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"

#include "httpsCredentials.h"
#include "handshake.h"

#if defined(OBS_ARDUINO_HTTPS_PROBE)
#include "nvs.h"
#elif ESP_IDF_VERSION_MAJOR >= 6 && CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE
#error "The application-only test must not write PHY calibration to NVS"
#endif

#if !CONFIG_ESP_HTTPS_SERVER_ENABLE
#error "Missing HTTPS support required by the migration test app"
#endif

static const char *TAG = "obs_tls";

typedef struct {
    const uint8_t *key;
    size_t key_len;
    const uint8_t *cert;
    size_t cert_len;
    const char *name;
} identity_t;

static obs_tls_ec_identity ec_der;
// A two-byte big-endian certificate length, then certificate DER and PKCS#1 DER.
static uint8_t legacy_der[4096];
static identity_t legacy;
static TaskHandle_t test_task;

static void log_memory(const char *phase)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    printf("obs_tls: %s: internal heap free=%zu minimum=%zu, task stack headroom=%u bytes\n",
           phase, heap_caps_get_free_size(caps), heap_caps_get_minimum_free_size(caps),
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static esp_err_t get_status(httpd_req_t *req)
{
    log_memory("HTTPS GET");
    const identity_t *id = req->user_ctx;
    return httpd_resp_sendstr(req, id->name);
}

static esp_err_t get_cert(httpd_req_t *req)
{
    const identity_t *id = req->user_ctx;
    httpd_resp_set_type(req, "application/pkix-cert");
    return httpd_resp_send(req, (const char *)id->cert, id->cert_len);
}

static esp_err_t load_legacy(httpd_req_t *req)
{
    if (legacy.key_len || req->content_len < 4 || req->content_len > sizeof(legacy_der)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid fixture size or state");
    }
    size_t received = 0;
    while (received < req->content_len) {
        int count = httpd_req_recv(req, (char *)legacy_der + received, req->content_len - received);
        if (count <= 0) {
            mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
            return ESP_FAIL;
        }
        received += count;
    }

    size_t cert_len = ((size_t)legacy_der[0] << 8) | legacy_der[1];
    if (cert_len == 0 || cert_len >= received - 2) {
        mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid certificate length");
    }
    const identity_t fixture = {
        .cert = legacy_der + 2,
        .cert_len = cert_len,
        .key = legacy_der + 2 + cert_len,
        .key_len = received - 2 - cert_len,
        .name = "RSA",
    };
    int ret = obs_tls_check_pair(fixture.key, fixture.key_len, fixture.cert, fixture.cert_len, true);
    if (ret != 0) {
        ESP_LOGE(TAG, "Legacy fixture parse or key check failed: %d", ret);
        mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid RSA pair");
    }

    esp_err_t result = httpd_resp_sendstr(req, "Legacy RSA pair verified");
    if (result == ESP_OK) {
        legacy = fixture;
        log_memory("RSA fixture import");
        xTaskNotifyGive(test_task);
    } else {
        mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
    }
    return result;
}

#ifdef OBS_TLS_PERSISTENT_HTTPS
static esp_err_t restart_listener(httpd_req_t *req)
{
    esp_err_t result = httpd_resp_sendstr(req, "Restarting");
    if (result == ESP_OK) xTaskNotifyGive(test_task);
    return result;
}
#endif

static httpd_handle_t start_server(identity_t *id, bool accept_fixture)
{
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
#if ESP_IDF_VERSION_MAJOR >= 5
    config.servercert = id->cert;
    config.servercert_len = id->cert_len;
#else
    config.cacert_pem = id->cert;
    config.cacert_len = id->cert_len;
#endif
    config.prvtkey_pem = id->key;
    config.prvtkey_len = id->key_len;
    config.httpd.max_open_sockets = 2;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_ssl_start(&server, &config));
    const httpd_uri_t status = {
        .uri = "/", .method = HTTP_GET, .handler = get_status, .user_ctx = id,
    };
    const httpd_uri_t cert = {
        .uri = "/cert", .method = HTTP_GET, .handler = get_cert, .user_ctx = id,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &status));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &cert));
    if (accept_fixture) {
        const httpd_uri_t fixture = {
            .uri = "/legacy", .method = HTTP_POST, .handler = load_legacy,
        };
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &fixture));
    }
#ifdef OBS_TLS_PERSISTENT_HTTPS
    const httpd_uri_t restart = {
        .uri = "/restart", .method = HTTP_POST, .handler = restart_listener,
    };
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &restart));
#endif
    printf("obs_tls: %s ready on port 443\n", id->name);
    return server;
}

static void stop_server(httpd_handle_t server)
{
#if ESP_IDF_VERSION_MAJOR >= 6
    ESP_ERROR_CHECK(httpd_ssl_stop(server));
#else
    httpd_ssl_stop(server);
#endif
}

void start_test_ap(uint8_t ap_ipv4[4])
{
#ifdef OBS_ARDUINO_HTTPS_PROBE
    // The prebuilt SDK enables PHY persistence. With the default NVS
    // partition uninitialized, the PHY driver cannot open it to save data.
    nvs_handle_t handle;
    const esp_err_t nvs_status = nvs_open("phy", NVS_READONLY, &handle);
    if (nvs_status == ESP_OK) nvs_close(handle);
    ESP_ERROR_CHECK(nvs_status == ESP_ERR_NVS_NOT_INITIALIZED ? ESP_OK : ESP_ERR_INVALID_STATE);
#endif
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (ap == NULL) {
        ESP_ERROR_CHECK(ESP_FAIL);
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    // Both probes start the AP with NVS deinitialized. The Arduino SDK
    // enables PHY persistence at build time.
    init.nvs_enable = 0;
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    wifi_config_t config = {
        .ap = {
            .ssid = "OBS-native-HTTPS-test", .password = "OBS-disposable-test",
            .channel = 1, .authmode = WIFI_AUTH_WPA2_PSK, .max_connection = 1,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    for (int i = 0; i < 100 && !esp_netif_is_netif_up(ap); ++i) {
        vTaskDelay(pdMS_TO_TICKS(20) + 1);
    }
    if (!esp_netif_is_netif_up(ap)) ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);

    esp_netif_ip_info_t info;
#ifdef OBS_TLS_PERSISTENT_HTTPS
    // Exercise the production OBS subnet instead of the SDK default.
    ESP_ERROR_CHECK(esp_netif_dhcps_stop(ap));
    info.ip.addr = ESP_IP4TOADDR(172, 20, 0, 1);
    info.gw = info.ip;
    info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(ap, &info));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(ap));
#endif
    ESP_ERROR_CHECK(esp_netif_get_ip_info(ap, &info));
    if (info.ip.addr == 0) ESP_ERROR_CHECK(ESP_ERR_INVALID_STATE);
    memcpy(ap_ipv4, &info.ip.addr, 4);
    printf("obs_tls: AP address " IPSTR "\n", IP2STR(&info.ip));
}

void run_handshake_test(void)
{
    uint8_t ap_ipv4[4];
    start_test_ap(ap_ipv4);
    test_task = xTaskGetCurrentTaskHandle();
    const int64_t start = esp_timer_get_time();
    int ret = obs_tls_generate_ec(&ec_der, "20250101000000", "20350101000000", ap_ipv4);
    printf("obs_tls: P-256 generation and DER round-trip: %lld us\n", esp_timer_get_time() - start);
    if (ret != 0) {
        ESP_LOGE(TAG, "EC credential check failed: %d", ret);
        obs_tls_clear_ec(&ec_der);
        ESP_ERROR_CHECK(esp_wifi_stop());
        return;
    }
    log_memory("P-256 round-trip");
    identity_t ec = {
        .key = ec_der.key, .key_len = ec_der.key_len,
        .cert = ec_der.cert, .cert_len = ec_der.cert_len,
        .name = "P-256",
    };
    httpd_handle_t server = start_server(&ec, true);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(300000)) != 0) {
        stop_server(server);
        obs_tls_clear_ec(&ec_der);
        server = start_server(&legacy, false);
        vTaskDelay(pdMS_TO_TICKS(180000));
    }
    stop_server(server);
    obs_tls_clear_ec(&ec_der);
    mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
    ESP_ERROR_CHECK(esp_wifi_stop());
    log_memory("Test finished");
}

#ifdef OBS_TLS_PERSISTENT_HTTPS
void serve_persisted_identity(const uint8_t *key, size_t key_len, const uint8_t *cert,
                              size_t cert_len, const char *name)
{
    identity_t identity = {
        .key = key, .key_len = key_len, .cert = cert, .cert_len = cert_len, .name = name,
    };
    test_task = xTaskGetCurrentTaskHandle();
    bool restart;
    do {
        httpd_handle_t server = start_server(&identity, false);
        restart = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(300000)) != 0;
        stop_server(server);
        log_memory("Persistent listener stopped");
    } while (restart);
    ESP_ERROR_CHECK(esp_wifi_stop());
}
#endif
