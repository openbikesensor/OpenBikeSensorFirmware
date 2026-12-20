#ifndef OPENBIKESENSORFIRMWARE_HTTPS_CREDENTIALS_H
#define OPENBIKESENSORFIRMWARE_HTTPS_CREDENTIALS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t key[256];
    uint8_t cert[768];
    size_t key_len;
    size_t cert_len;
} obs_tls_ec_identity;

// Call once Wi-Fi provides entropy. Validity strings are UTC YYYYMMDDhhmmss.
// This overwrites the output buffer. Keep an active TLS identity in a separate buffer.
int obs_tls_generate_ec(obs_tls_ec_identity *id, const char *not_before,
                         const char *not_after, const uint8_t ap_ipv4[4]);
void obs_tls_clear_ec(obs_tls_ec_identity *id);

// Check the DER key type and that the certificate contains its public key.
int obs_tls_check_pair(const uint8_t *key_der, size_t key_len,
                       const uint8_t *cert_der, size_t cert_len, bool is_rsa);

#ifdef __cplusplus
}
#endif

#endif
