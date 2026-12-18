#ifndef OPENBIKESENSORFIRMWARE_HTTPS_SPIFFS_STORAGE_H
#define OPENBIKESENSORFIRMWARE_HTTPS_SPIFFS_STORAGE_H

#include "httpsIdentityStore.h"

// Use the existing SPIFFS mount at /spiffs and the initialized default NVS
// partition. Do not mount, format or initialize either partition here.
class HttpsSpiffsStorage final : public HttpsIdentityStorage {
public:
  HttpsStoreResult read(const char *path, uint8_t *data, size_t capacity,
                        size_t &length) override;
  HttpsStoreResult write(const char *path, const uint8_t *data, size_t length) override;
  HttpsStoreResult removeFile(const char *path) override;
  HttpsStoreResult readGeneration(uint32_t &generation) override;
  HttpsStoreResult commitGeneration(uint32_t generation) override;
};

#endif
