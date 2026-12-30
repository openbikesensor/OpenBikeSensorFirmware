#ifndef OBS_NVSSTORE_H
#define OBS_NVSSTORE_H

#include <Arduino.h>
#include <nvs.h>

/* Small RAII wrapper around the native ESP-IDF NVS API. One namespace per
 * user. NVS writes are atomic per key and wear-levelled, so this is suited
 * for small state that must survive a power-off at any time. The NVS flash
 * itself is initialised by the Arduino core. */
class NvsStore {
  public:
    explicit NvsStore(const char *nameSpace, bool readOnly = true);
    ~NvsStore();
    NvsStore(const NvsStore &) = delete;
    NvsStore &operator=(const NvsStore &) = delete;

    bool isOpen() const { return mOpen; }

    uint32_t getU32(const char *key, uint32_t defaultValue = 0) const;
    uint8_t getU8(const char *key, uint8_t defaultValue = 0) const;

    bool setU32(const char *key, uint32_t value);
    bool setU8(const char *key, uint8_t value);

    /* Returns the size in bytes, 0 if missing or larger than the buffer. */
    size_t getBlob(const char *key, void *data, size_t capacity) const;
    /* An empty blob removes the key. */
    bool setBlob(const char *key, const void *data, size_t size);

    bool eraseAll();
    bool commit();

  private:
    nvs_handle_t mHandle = 0;
    bool mOpen = false;
};

#endif
