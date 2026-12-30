#include "nvsstore.h"

NvsStore::NvsStore(const char *nameSpace, bool readOnly) {
  const esp_err_t err = nvs_open(nameSpace, readOnly ? NVS_READONLY : NVS_READWRITE, &mHandle);
  mOpen = err == ESP_OK;
  if (!mOpen && !(readOnly && err == ESP_ERR_NVS_NOT_FOUND)) {
    log_e("nvs_open(%s) failed: %s", nameSpace, esp_err_to_name(err));
  }
}

NvsStore::~NvsStore() {
  if (mOpen) {
    nvs_close(mHandle);
  }
}

uint32_t NvsStore::getU32(const char *key, uint32_t defaultValue) const {
  uint32_t value = defaultValue;
  if (!mOpen || nvs_get_u32(mHandle, key, &value) != ESP_OK) {
    return defaultValue;
  }
  return value;
}

uint8_t NvsStore::getU8(const char *key, uint8_t defaultValue) const {
  uint8_t value = defaultValue;
  if (!mOpen || nvs_get_u8(mHandle, key, &value) != ESP_OK) {
    return defaultValue;
  }
  return value;
}

bool NvsStore::setU32(const char *key, uint32_t value) {
  return mOpen && nvs_set_u32(mHandle, key, value) == ESP_OK;
}

bool NvsStore::setU8(const char *key, uint8_t value) {
  return mOpen && nvs_set_u8(mHandle, key, value) == ESP_OK;
}

size_t NvsStore::getBlob(const char *key, void *data, size_t capacity) const {
  size_t size = capacity;
  return mOpen && nvs_get_blob(mHandle, key, data, &size) == ESP_OK ? size : 0;
}

bool NvsStore::setBlob(const char *key, const void *data, size_t size) {
  if (!mOpen) {
    return false;
  }
  if (size == 0) {
    const esp_err_t err = nvs_erase_key(mHandle, key);
    return err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND;
  }
  return nvs_set_blob(mHandle, key, data, size) == ESP_OK;
}

bool NvsStore::eraseAll() {
  return mOpen && nvs_erase_all(mHandle) == ESP_OK;
}

bool NvsStore::commit() {
  return mOpen && nvs_commit(mHandle) == ESP_OK;
}
