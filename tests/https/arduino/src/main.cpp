// Link probe for the ESP-IDF and Mbed TLS APIs shipped with production Arduino.
#include <Arduino.h>
#include <bootloader_random.h>
#include <mbedtls/platform_util.h>
#include <esp_https_server.h>
#include <esp_system.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

#if !CONFIG_ESP_HTTPS_SERVER_ENABLE || !defined(MBEDTLS_ECP_DP_SECP256R1_ENABLED) || \
    !defined(MBEDTLS_ECDSA_C) || !defined(MBEDTLS_SHA256_C) || !defined(MBEDTLS_RSA_C) || \
    !defined(MBEDTLS_PK_PARSE_C) || !defined(MBEDTLS_PK_WRITE_C) || \
    !defined(MBEDTLS_X509_CRT_PARSE_C) || !defined(MBEDTLS_X509_CRT_WRITE_C)
#error "Missing native HTTPS or credential support in the Arduino SDK"
#endif

static int randomBytes(void *, unsigned char *output, size_t length) {
  esp_fill_random(output, length);
  return 0;
}

// These buffers belong to the probe and remain valid while the server is alive.
static unsigned char keyDer[256];
static unsigned char certDer[512];

static int probe(mbedtls_pk_context &key, mbedtls_pk_context &parsedKey,
                 mbedtls_x509write_cert &writer, mbedtls_x509_crt &cert,
                 mbedtls_mpi &serial) {
  int result = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
  if (result != 0) return result;
  result = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                               randomBytes, nullptr);
  if (result != 0) return result;

  const int keyLength = mbedtls_pk_write_key_der(&key, keyDer, sizeof(keyDer));
  if (keyLength < 0) return keyLength;
  const auto *keyStart = keyDer + sizeof(keyDer) - keyLength;
  result = mbedtls_pk_parse_key(&parsedKey, keyStart, keyLength, nullptr, 0);
  if (result != 0) return result;

  mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&writer, &parsedKey);
  mbedtls_x509write_crt_set_issuer_key(&writer, &parsedKey);
  result = mbedtls_mpi_lset(&serial, 1);
  if (result != 0) return result;
  result = mbedtls_x509write_crt_set_serial(&writer, &serial);
  if (result != 0) return result;
  result = mbedtls_x509write_crt_set_subject_name(&writer, "CN=OBS link probe");
  if (result != 0) return result;
  result = mbedtls_x509write_crt_set_issuer_name(&writer, "CN=OBS link probe");
  if (result != 0) return result;
  result = mbedtls_x509write_crt_set_validity(&writer, "20260101000000", "20270101000000");
  if (result != 0) return result;

  const int certLength = mbedtls_x509write_crt_der(&writer, certDer, sizeof(certDer),
                                                  randomBytes, nullptr);
  if (certLength < 0) return certLength;
  const auto *certStart = certDer + sizeof(certDer) - certLength;
  result = mbedtls_x509_crt_parse_der(&cert, certStart, certLength);
  if (result != 0) return result;
  result = mbedtls_pk_check_pair(&cert.pk, &parsedKey);
  if (result != 0) return result;

  httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
  config.cacert_pem = certStart;
  config.cacert_len = certLength;
  config.prvtkey_pem = keyStart;
  config.prvtkey_len = keyLength;
  httpd_handle_t server = nullptr;
  result = httpd_ssl_start(&server, &config);
  if (result == ESP_OK) httpd_ssl_stop(server);
  return result;
}

void setup() {
  Serial.begin(115200);
  mbedtls_pk_context key, parsedKey;
  mbedtls_x509write_cert writer;
  mbedtls_x509_crt cert;
  mbedtls_mpi serial;
  mbedtls_pk_init(&key);
  mbedtls_pk_init(&parsedKey);
  mbedtls_x509write_crt_init(&writer);
  mbedtls_x509_crt_init(&cert);
  mbedtls_mpi_init(&serial);
  // Enable the ESP32 entropy source before generating the disposable key.
  bootloader_random_enable();
  const int result = probe(key, parsedKey, writer, cert, serial);
  bootloader_random_disable();
  mbedtls_mpi_free(&serial);
  mbedtls_x509_crt_free(&cert);
  mbedtls_x509write_crt_free(&writer);
  mbedtls_pk_free(&parsedKey);
  mbedtls_pk_free(&key);
  mbedtls_platform_zeroize(keyDer, sizeof(keyDer));
  Serial.printf("Native HTTPS probe: %d\n", result);
}

void loop() {}
