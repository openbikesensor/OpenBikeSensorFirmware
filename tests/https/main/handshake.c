#include <stdint.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#if CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE
#error "The application-only test must not write PHY calibration to NVS"
#endif

static const char *TAG = "obs_tls";

typedef struct {
    const uint8_t *key;
    size_t key_len;
    const uint8_t *cert;
    size_t cert_len;
} identity_t;

static uint8_t ec_key_der[256];
static uint8_t ec_cert_der[768];
// A two-byte big-endian certificate length, then certificate DER and PKCS#1 DER.
static uint8_t legacy_der[4096];
static identity_t legacy;
static TaskHandle_t test_task;

static void log_memory(const char *phase)
{
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "%s: internal heap free=%zu minimum=%zu, task stack headroom=%u bytes",
             phase, heap_caps_get_free_size(caps), heap_caps_get_minimum_free_size(caps),
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static int check_pair(const identity_t *id, psa_key_type_t key_type)
{
    mbedtls_pk_context key;
    mbedtls_x509_crt cert;
    mbedtls_pk_init(&key);
    mbedtls_x509_crt_init(&cert);
    int ret = mbedtls_pk_parse_key(&key, id->key, id->key_len, NULL, 0);
    if (ret == 0) ret = mbedtls_x509_crt_parse_der(&cert, id->cert, id->cert_len);
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    if (ret == 0) ret = mbedtls_pk_get_psa_attributes(&key, PSA_KEY_USAGE_SIGN_HASH, &attrs);
    if (ret == 0 && psa_get_key_type(&attrs) != key_type) ret = PSA_ERROR_INVALID_ARGUMENT;
    if (ret == 0) ret = mbedtls_pk_check_pair(&cert.pk, &key);
    psa_reset_key_attributes(&attrs);
    mbedtls_x509_crt_free(&cert);
    mbedtls_pk_free(&key);
    return ret;
}

static int generate_ec(identity_t *id)
{
    mbedtls_pk_context key;
    mbedtls_x509write_cert writer;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&writer);
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&attrs, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attrs, 256);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attrs, PSA_ALG_ECDSA(PSA_ALG_SHA_256));

    int64_t start = esp_timer_get_time();
    int ret = psa_generate_key(&attrs, &key_id);
    ESP_LOGI(TAG, "P-256 generation: %lld us, result=%d", esp_timer_get_time() - start, ret);
    if (ret != 0) goto cleanup;
    ret = mbedtls_pk_copy_from_psa(key_id, &key);
    psa_destroy_key(key_id);
    if (ret != 0) goto cleanup;

    ret = mbedtls_pk_write_key_der(&key, ec_key_der, sizeof(ec_key_der));
    if (ret < 0) goto cleanup;
    id->key_len = ret;
    id->key = ec_key_der + sizeof(ec_key_der) - id->key_len;

    uint8_t serial[16];
    ret = psa_generate_random(serial, sizeof(serial));
    if (ret != 0) goto cleanup;
    serial[0] = (serial[0] & 0x7f) | 1;
    mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer, &key);
    mbedtls_x509write_crt_set_issuer_key(&writer, &key);
    if ((ret = mbedtls_x509write_crt_set_serial_raw(&writer, serial, sizeof(serial))) != 0 ||
        (ret = mbedtls_x509write_crt_set_subject_name(&writer, "CN=OBS HTTPS test")) != 0 ||
        (ret = mbedtls_x509write_crt_set_issuer_name(&writer, "CN=OBS HTTPS test")) != 0 ||
        (ret = mbedtls_x509write_crt_set_validity(&writer, "20250101000000", "20350101000000")) != 0 ||
        (ret = mbedtls_x509write_crt_set_basic_constraints(&writer, 0, -1)) != 0 ||
        (ret = mbedtls_x509write_crt_set_key_usage(&writer, MBEDTLS_X509_KU_DIGITAL_SIGNATURE)) != 0) {
        goto cleanup;
    }
    ret = mbedtls_x509write_crt_der(&writer, ec_cert_der, sizeof(ec_cert_der));
    if (ret < 0) {
        ESP_LOGE(TAG, "X.509 DER write failed: %d", ret);
        goto cleanup;
    }
    id->cert_len = ret;
    id->cert = ec_cert_der + sizeof(ec_cert_der) - id->cert_len;
    ret = check_pair(id, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));

cleanup:
    mbedtls_x509write_crt_free(&writer);
    mbedtls_pk_free(&key);
    return ret;
}

static esp_err_t get_status(httpd_req_t *req)
{
    log_memory("HTTPS GET");
    return httpd_resp_sendstr(req, req->user_ctx);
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
    };
    int ret = check_pair(&fixture, PSA_KEY_TYPE_RSA_KEY_PAIR);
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

static httpd_handle_t start_server(identity_t *id, char *name, bool accept_fixture)
{
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.servercert = id->cert;
    config.servercert_len = id->cert_len;
    config.prvtkey_pem = id->key;
    config.prvtkey_len = id->key_len;
    config.httpd.max_open_sockets = 2;

    httpd_handle_t server = NULL;
    ESP_ERROR_CHECK(httpd_ssl_start(&server, &config));
    const httpd_uri_t status = {
        .uri = "/", .method = HTTP_GET, .handler = get_status, .user_ctx = name,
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
    ESP_LOGI(TAG, "%s ready on port 443", name);
    return server;
}

static void start_ap(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (esp_netif_create_default_wifi_ap() == NULL) {
        ESP_ERROR_CHECK(ESP_FAIL);
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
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
}

void run_handshake_test(void)
{
    start_ap();
    test_task = xTaskGetCurrentTaskHandle();
    ESP_ERROR_CHECK(psa_crypto_init());
    identity_t ec = {0};
    int ret = generate_ec(&ec);
    if (ret != 0) {
        ESP_LOGE(TAG, "EC credential check failed: %d", ret);
        mbedtls_platform_zeroize(ec_key_der, sizeof(ec_key_der));
        return;
    }
    log_memory("P-256 round-trip");
    httpd_handle_t server = start_server(&ec, "P-256", true);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(300000)) != 0) {
        ESP_ERROR_CHECK(httpd_ssl_stop(server));
        mbedtls_platform_zeroize(ec_key_der, sizeof(ec_key_der));
        server = start_server(&legacy, "RSA", false);
        vTaskDelay(pdMS_TO_TICKS(180000));
    }
    ESP_ERROR_CHECK(httpd_ssl_stop(server));
    mbedtls_platform_zeroize(ec_key_der, sizeof(ec_key_der));
    mbedtls_platform_zeroize(legacy_der, sizeof(legacy_der));
    ESP_ERROR_CHECK(esp_wifi_stop());
    log_memory("Test finished");
}
