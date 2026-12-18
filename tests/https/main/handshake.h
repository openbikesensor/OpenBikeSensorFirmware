#ifndef OBS_TEST_HTTPS_HANDSHAKE_H
#define OBS_TEST_HTTPS_HANDSHAKE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void run_handshake_test(void);

#ifdef OBS_TLS_PERSISTENT_HTTPS
// The caller owns the DER buffers until the probe has shut down.
void serve_persisted_identity(const uint8_t *key, size_t key_len, const uint8_t *cert,
                              size_t cert_len, const char *name);
#endif

#ifdef __cplusplus
}
#endif

#endif
