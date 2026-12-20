#ifndef OPENBIKESENSORFIRMWARE_HTTPS_IDENTITY_STORE_H
#define OPENBIKESENSORFIRMWARE_HTTPS_IDENTITY_STORE_H

#include "httpsCredentials.h"

enum class HttpsStoreResult {
  Ok,
  Absent,
  Incomplete,
  Invalid,
  TooLarge,
  IoError,
  GenerationLimit,
  MissingGeneration, // EC files exist without a committed generation.
  Retired, // Generation zero blocks all automatic selection and provisioning.
};

enum class HttpsIdentityType { None, Rsa, P256 };

struct HttpsIdentityBuffers {
  HttpsIdentityBuffers(uint8_t *key, size_t keyCapacity, uint8_t *cert, size_t certCapacity)
      : key(key), keyCapacity(keyCapacity), cert(cert), certCapacity(certCapacity) {}

  uint8_t *key;
  size_t keyCapacity;
  uint8_t *cert;
  size_t certCapacity;
  size_t keyLength = 0;
  size_t certLength = 0;
  HttpsIdentityType type = HttpsIdentityType::None;
};

class HttpsIdentityStorage {
public:
  virtual ~HttpsIdentityStorage() = default;
  // Report Absent only for a missing file on a mounted filesystem. Short
  // reads are IoError. With zero capacity, return Ok for an empty file
  // and TooLarge for a nonempty file without copying any data.
  virtual HttpsStoreResult read(const char *path, uint8_t *data, size_t capacity,
                                size_t &length) = 0;
  // Success requires writing and closing the entire file.
  virtual HttpsStoreResult write(const char *path, const uint8_t *data, size_t length) = 0;
  // Return Ok if the file was removed or was already absent.
  virtual HttpsStoreResult removeFile(const char *path) = 0;
  // The committed generation is shared by both slots. Return Absent if
  // provisioning has not committed; any metadata read failure is an error.
  virtual HttpsStoreResult readGeneration(uint32_t &generation) = 0;
  // A reset during commit must leave the previous or the new generation.
  virtual HttpsStoreResult commitGeneration(uint32_t generation) = 0;
};

// Serialize all operations for a filesystem. Use non-overlapping caller-owned
// buffers and clear key material after use.
HttpsStoreResult loadHttpsIdentity(HttpsIdentityStorage &storage, HttpsIdentityBuffers &output);

// Commit a generated P-256 pair. The caller decides when provisioning or
// regeneration is appropriate. Scratch is overwritten and cleared on return.
HttpsStoreResult commitHttpsIdentity(HttpsIdentityStorage &storage, const obs_tls_ec_identity &identity,
                                     obs_tls_ec_identity &scratch);

// Explicit destructive action only. Commit the retirement marker first, then
// remove RSA and both EC slots. Retry after an error before reporting success.
HttpsStoreResult retireHttpsIdentity(HttpsIdentityStorage &storage);

// Only after retirement and cleanup. Supply a freshly generated pair and
// separate scratch storage as for commitHttpsIdentity.
HttpsStoreResult recoverRetiredHttpsIdentity(HttpsIdentityStorage &storage,
                                            const obs_tls_ec_identity &identity,
                                            obs_tls_ec_identity &scratch);

#endif
