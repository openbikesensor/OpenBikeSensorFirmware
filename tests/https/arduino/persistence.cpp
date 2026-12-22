#include <cstdio>
#include <cstdlib>

#ifdef OBS_TLS_PERSISTENT_HTTPS
#include "esp_wifi.h"
#else
#include "bootloader_random.h"
#endif
#include "esp_spiffs.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/md.h"
#include "nvs_flash.h"

#include "httpsSpiffsStorage.h"
#include "httpsValidity.h"
#include "../main/handshake.h"

namespace {

using Result = HttpsStoreResult;

// Allow the legacy RSA fixtures as well as the smaller P-256 format.
uint8_t key[2048];
uint8_t cert[2048];

Result provision(HttpsSpiffsStorage &storage, const uint8_t apIp[4]) {
  // The standalone probe has no synchronized clock.
  HttpsValidity validity;
  if (!makeHttpsValidity(nullptr, std::atoi(__DATE__ + 7), validity)) return Result::Invalid;
  obs_tls_ec_identity generated;
  obs_tls_ec_identity scratch;
#ifndef OBS_TLS_PERSISTENT_HTTPS
  bootloader_random_enable();
#endif
  const int generatedResult = obs_tls_generate_ec(&generated, validity.notBefore,
                                                   validity.notAfter, apIp);
#ifndef OBS_TLS_PERSISTENT_HTTPS
  bootloader_random_disable();
#endif
  const Result result = generatedResult == 0 ? commitHttpsIdentity(storage, generated, scratch)
                                             : Result::Invalid;
  obs_tls_clear_ec(&generated);
  return result;
}

bool checkIdentity(HttpsSpiffsStorage &storage, HttpsIdentityBuffers &identity,
                   const uint8_t apIp[4]) {
  Result result = loadHttpsIdentity(storage, identity);
  if (result == Result::Absent) {
    std::printf("obs_tls: provisioning P-256\n");
    result = provision(storage, apIp);
    if (result == Result::Ok) result = loadHttpsIdentity(storage, identity);
  }
  if (result == Result::Retired) {
    std::printf("obs_tls: identity retired, explicit recovery required\n");
    return false;
  }
  if (result == Result::MissingGeneration) {
    std::printf("obs_tls: EC files present without obs_tls/generation\n");
    return false;
  }
  if (result != Result::Ok) {
    std::printf("obs_tls: identity storage failed (%d)\n", static_cast<int>(result));
    return false;
  }
  uint8_t fingerprint[32];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                 cert, identity.certLength, fingerprint) != 0) {
    std::printf("obs_tls: certificate digest failed\n");
    return false;
  }
  std::printf("obs_tls: %s certificate SHA-256 ", identity.type == HttpsIdentityType::Rsa ? "RSA" : "P-256");
  for (uint8_t byte : fingerprint) std::printf("%02x", static_cast<unsigned>(byte));
  std::printf("\n");
  return true;
}

} // namespace

extern "C" void run_persistence_test() {
  esp_vfs_spiffs_conf_t mount{};
  mount.base_path = "/spiffs";
  mount.max_files = 4;
  esp_err_t error = esp_vfs_spiffs_register(&mount);
  if (error != ESP_OK) {
    std::printf("obs_tls: SPIFFS mount failed (%s)\n", esp_err_to_name(error));
    return;
  }

  HttpsSpiffsStorage storage;
  HttpsIdentityBuffers identity{key, sizeof(key), cert, sizeof(cert)};
#ifdef OBS_TLS_PERSISTENT_HTTPS
  uint8_t apIp[4];
  start_test_ap(apIp);
#else
  // The serial-only storage test never starts a radio.
  const uint8_t apIp[] = {192, 168, 4, 1};
#endif
  error = nvs_flash_init();
  bool loaded = false;
  if (error == ESP_OK) {
    loaded = checkIdentity(storage, identity, apIp);
  } else {
    std::printf("obs_tls: NVS init failed (%s)\n", esp_err_to_name(error));
  }
  esp_vfs_spiffs_unregister(mount.partition_label);
#ifdef OBS_TLS_PERSISTENT_HTTPS
  if (error == ESP_OK && nvs_flash_deinit() == ESP_OK && loaded) {
    serve_persisted_identity(key, identity.keyLength, cert, identity.certLength,
                             identity.type == HttpsIdentityType::Rsa ? "RSA" : "P-256");
  } else {
    ESP_ERROR_CHECK(esp_wifi_stop());
  }
#else
  (void)loaded;
#endif
  mbedtls_platform_zeroize(key, sizeof(key));
}
