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
  // reads are IoError. Report TooLarge without reading past capacity.
  virtual HttpsStoreResult read(const char *path, uint8_t *data, size_t capacity,
                                size_t &length) = 0;
  // Success requires writing and closing the entire file.
  virtual HttpsStoreResult write(const char *path, const uint8_t *data, size_t length) = 0;
  virtual HttpsStoreResult remove(const char *path) = 0;
  // Publish a verified marker to an absent path. A reset during publication
  // must leave the destination either absent or containing the whole marker.
  virtual HttpsStoreResult publish(const char *stagedPath, const char *path) = 0;
};

// Serialize all operations for a filesystem. Use non-overlapping caller-owned
// buffers and clear key material after use.
HttpsStoreResult loadHttpsIdentity(HttpsIdentityStorage &storage, HttpsIdentityBuffers &output);

// Commit a generated P-256 pair. The caller decides when provisioning or
// regeneration is appropriate. Scratch is overwritten and cleared on return.
HttpsStoreResult commitHttpsIdentity(HttpsIdentityStorage &storage, const obs_tls_ec_identity &identity,
                                     obs_tls_ec_identity &scratch);

#endif
