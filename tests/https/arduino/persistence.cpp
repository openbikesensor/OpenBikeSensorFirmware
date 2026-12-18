#include <cstdio>
#include <cstdlib>

#include "bootloader_random.h"
#include "esp_spiffs.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "nvs_flash.h"

#include "httpsSpiffsStorage.h"
#include "httpsValidity.h"
#include "../main/handshake.h"

namespace {

using Result = HttpsStoreResult;

// Allow the legacy RSA fixtures as well as the smaller P-256 format.
uint8_t key[2048];
uint8_t cert[2048];

Result provision(HttpsSpiffsStorage &storage) {
  // The standalone probe has no synchronized clock.
  HttpsValidity validity;
  if (!makeHttpsValidity(nullptr, std::atoi(__DATE__ + 7), validity)) return Result::Invalid;
  obs_tls_ec_identity generated;
  obs_tls_ec_identity scratch;
  const uint8_t testIp[] = {192, 168, 4, 1};
  bootloader_random_enable();
  const int generatedResult = obs_tls_generate_ec(&generated, validity.notBefore,
                                                   validity.notAfter, testIp);
  bootloader_random_disable();
  const Result result = generatedResult == 0 ? commitHttpsIdentity(storage, generated, scratch)
                                             : Result::Invalid;
  obs_tls_clear_ec(&generated);
  return result;
}

bool checkIdentity(HttpsSpiffsStorage &storage, HttpsIdentityBuffers &identity) {
  Result result = loadHttpsIdentity(storage, identity);
  if (result == Result::Absent) {
    std::printf("obs_tls: provisioning P-256\n");
    result = provision(storage);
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
  if (mbedtls_sha256_ret(cert, identity.certLength, fingerprint, 0) != 0) {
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
  error = nvs_flash_init();
  bool loaded = false;
  if (error == ESP_OK) {
    loaded = checkIdentity(storage, identity);
  } else {
    std::printf("obs_tls: NVS init failed (%s)\n", esp_err_to_name(error));
  }
  esp_vfs_spiffs_unregister(mount.partition_label);
#ifdef OBS_TLS_PERSISTENT_HTTPS
  if (loaded && nvs_flash_deinit() == ESP_OK) {
    serve_persisted_identity(key, identity.keyLength, cert, identity.certLength,
                             identity.type == HttpsIdentityType::Rsa ? "RSA" : "P-256");
  }
#else
  (void)loaded;
#endif
  mbedtls_platform_zeroize(key, sizeof(key));
}
