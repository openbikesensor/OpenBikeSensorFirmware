#include "httpsSpiffsStorage.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_spiffs.h"
#include "nvs.h"

namespace {

using Result = HttpsStoreResult;
constexpr char nvsNamespace[] = "obs_tls";
constexpr char generationKey[] = "generation";

using FullPath = char[sizeof("/spiffs") + 32];

bool makePath(const char *path, FullPath &fullPath) {
  // Default SPIFFS VFS mount and flat credential paths.
  const int length = std::snprintf(fullPath, sizeof(fullPath), "/spiffs%s", path);
  if (length < 0 || static_cast<size_t>(length) >= sizeof(fullPath)) {
    errno = ENAMETOOLONG;
    return false;
  }
  return true;
}

int openFile(const char *path, int flags) {
  FullPath fullPath;
  if (!makePath(path, fullPath)) return -1;
  return open(fullPath, flags, 0600);
}

} // namespace

HttpsStoreResult HttpsSpiffsStorage::read(const char *path, uint8_t *data, size_t capacity,
                                        size_t &length) {
  length = 0;
  if (!esp_spiffs_mounted(nullptr)) return Result::IoError;
  const int fd = openFile(path, O_RDONLY);
  if (fd < 0) return errno == ENOENT ? Result::Absent : Result::IoError;

  struct stat info;
  Result result = Result::IoError;
  size_t size = 0;
  if (fstat(fd, &info) == 0 && info.st_size >= 0) {
    size = static_cast<size_t>(info.st_size);
    if (size > capacity) {
      result = Result::TooLarge;
    } else if (size == 0 || ::read(fd, data, size) == static_cast<ssize_t>(size)) {
      result = Result::Ok;
    }
  }
  if (close(fd) != 0) return Result::IoError;
  if (result == Result::Ok) length = size;
  return result;
}

HttpsStoreResult HttpsSpiffsStorage::write(const char *path, const uint8_t *data, size_t length) {
  if (!esp_spiffs_mounted(nullptr)) return Result::IoError;
  const int fd = openFile(path, O_WRONLY | O_CREAT | O_TRUNC);
  if (fd < 0) return Result::IoError;
  const bool written = ::write(fd, data, length) == static_cast<ssize_t>(length);
  // SPIFFS_close flushes its write cache. The ESP-IDF 4.4 VFS has no fsync
  // hook for SPIFFS. The store reopens and compares both files before commit.
  const int closed = close(fd);
  return written && closed == 0 ? Result::Ok : Result::IoError;
}

HttpsStoreResult HttpsSpiffsStorage::removeFile(const char *path) {
  FullPath fullPath;
  if (!esp_spiffs_mounted(nullptr) || !makePath(path, fullPath)) return Result::IoError;
  return unlink(fullPath) == 0 || errno == ENOENT ? Result::Ok : Result::IoError;
}

HttpsStoreResult HttpsSpiffsStorage::readGeneration(uint32_t &generation) {
  generation = 0;
  if (!esp_spiffs_mounted(nullptr)) return Result::IoError;
  nvs_handle_t handle;
  esp_err_t error = nvs_open(nvsNamespace, NVS_READONLY, &handle);
  if (error == ESP_OK) {
    error = nvs_get_u32(handle, generationKey, &generation);
    nvs_close(handle);
  }
  if (error == ESP_ERR_NVS_NOT_FOUND) return Result::Absent;
  if (error == ESP_ERR_NVS_TYPE_MISMATCH) return Result::Invalid;
  return error == ESP_OK ? Result::Ok : Result::IoError;
}

HttpsStoreResult HttpsSpiffsStorage::commitGeneration(uint32_t generation) {
  nvs_handle_t handle;
  esp_err_t error = nvs_open(nvsNamespace, NVS_READWRITE, &handle);
  if (error != ESP_OK) return Result::IoError;
  error = nvs_set_u32(handle, generationKey, generation);
  if (error == ESP_OK) error = nvs_commit(handle);
  nvs_close(handle);
  return error == ESP_OK ? Result::Ok : Result::IoError;
}
