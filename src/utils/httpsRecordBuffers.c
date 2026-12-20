#include "httpsRecordBuffers.h"

#include "esp_idf_version.h"
#include "sdkconfig.h"

#if ESP_IDF_VERSION_MAJOR == 4 && defined(CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC)
#include <stdatomic.h>
#include "mbedtls/platform.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl_internal.h"

// Arduino ESP32 2.0.17 uses fixed-size TLS records. After large SD transfers
// the heap can have ample free bytes but no two contiguous 16 KiB blocks.
// Reserve one session before accepting requests. The allocator is shared
// with outbound clients, so a busy slot must fall back to the SDK allocator.
typedef struct {
    void *data;
    size_t size;
    atomic_flag busy;
} Record;

static Record records[] = {
    {NULL, MBEDTLS_SSL_IN_BUFFER_LEN, ATOMIC_FLAG_INIT},
    {NULL, MBEDTLS_SSL_OUT_BUFFER_LEN, ATOMIC_FLAG_INIT},
};

#define RECORD_COUNT (sizeof(records) / sizeof(records[0]))

static void *recordCalloc(size_t count, size_t size)
{
    if (count == 1) {
        for (size_t i = 0; i < RECORD_COUNT; ++i) {
            Record *slot = &records[i];
            if (size == slot->size && !atomic_flag_test_and_set(&slot->busy))
                return slot->data;
        }
    }
    return MBEDTLS_PLATFORM_STD_CALLOC(count, size);
}

static void recordFree(void *data)
{
    if (!data) return;
    for (size_t i = 0; i < RECORD_COUNT; ++i) {
        Record *slot = &records[i];
        if (slot->data == data) {
            mbedtls_platform_zeroize(data, slot->size);
            atomic_flag_clear(&slot->busy);
            return;
        }
    }
    MBEDTLS_PLATFORM_STD_FREE(data);
}

void releaseHttpsRecordBuffers(void)
{
    mbedtls_platform_set_calloc_free(MBEDTLS_PLATFORM_STD_CALLOC, MBEDTLS_PLATFORM_STD_FREE);
    for (size_t i = 0; i < RECORD_COUNT; ++i) {
        MBEDTLS_PLATFORM_STD_FREE(records[i].data);
        records[i].data = NULL;
    }
}

bool reserveHttpsRecordBuffers(void)
{
    for (size_t i = 0; i < RECORD_COUNT; ++i) {
        records[i].data = MBEDTLS_PLATFORM_STD_CALLOC(1, records[i].size);
        if (!records[i].data) {
            releaseHttpsRecordBuffers();
            return false;
        }
    }
    if (mbedtls_platform_set_calloc_free(recordCalloc, recordFree) == 0) return true;
    releaseHttpsRecordBuffers();
    return false;
}
#else
// Other SDKs manage their TLS buffers themselves.
bool reserveHttpsRecordBuffers(void) { return true; }
void releaseHttpsRecordBuffers(void) {}
#endif
