#include "httpsCredentials.h"

#include <string.h>

#include "esp_idf_version.h"
#include "mbedtls/asn1.h"
#include "mbedtls/oid.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/x509_crt.h"

#if ESP_IDF_VERSION_MAJOR >= 6
#include "psa/crypto.h"
#else
#if ESP_IDF_VERSION_MAJOR == 5
#include "esp_random.h"
#else
#include "esp_system.h"
#endif
#include "mbedtls/ecp.h"

static int random_bytes(void *context, unsigned char *output, size_t length)
{
    (void)context;
    esp_fill_random(output, length);
    return 0;
}
#endif

static bool is_der_sequence(const uint8_t *der, size_t length)
{
    if (!der || length == 0) return false;
    unsigned char *cursor = (unsigned char *)der;
    const unsigned char *end = der + length;
    size_t content_length;
    return mbedtls_asn1_get_tag(&cursor, end, &content_length,
                               MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE) == 0 &&
           content_length == (size_t)(end - cursor);
}

int obs_tls_check_pair(const uint8_t *key_der, size_t key_len,
                       const uint8_t *cert_der, size_t cert_len, bool is_rsa)
{
    if (!is_der_sequence(key_der, key_len) || !is_der_sequence(cert_der, cert_len)) {
        return MBEDTLS_ERR_PK_BAD_INPUT_DATA;
    }
#if ESP_IDF_VERSION_MAJOR >= 6
    int init = psa_crypto_init();
    if (init != PSA_SUCCESS) return init;
#endif
    mbedtls_pk_context key;
    mbedtls_x509_crt cert;
    mbedtls_pk_init(&key);
    mbedtls_x509_crt_init(&cert);
#if ESP_IDF_VERSION_MAJOR == 5
    int ret = mbedtls_pk_parse_key(&key, key_der, key_len, NULL, 0, random_bytes, NULL);
#else
    int ret = mbedtls_pk_parse_key(&key, key_der, key_len, NULL, 0);
#endif
    if (ret == 0) ret = mbedtls_x509_crt_parse_der(&cert, cert_der, cert_len);
#if ESP_IDF_VERSION_MAJOR >= 6
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    const psa_key_type_t key_type = is_rsa ? PSA_KEY_TYPE_RSA_KEY_PAIR
                                         : PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1);
    if (ret == 0) ret = mbedtls_pk_get_psa_attributes(&key, PSA_KEY_USAGE_SIGN_HASH, &attrs);
    if (ret == 0 && (psa_get_key_type(&attrs) != key_type ||
                     (!is_rsa && psa_get_key_bits(&attrs) != 256))) {
        ret = PSA_ERROR_INVALID_ARGUMENT;
    }
    if (ret == 0) ret = mbedtls_pk_check_pair(&cert.pk, &key);
    psa_reset_key_attributes(&attrs);
#else
    const mbedtls_pk_type_t key_type = is_rsa ? MBEDTLS_PK_RSA : MBEDTLS_PK_ECKEY;
    if (ret == 0 && !mbedtls_pk_can_do(&key, key_type)) {
        ret = MBEDTLS_ERR_PK_TYPE_MISMATCH;
    }
    if (ret == 0 && !is_rsa) {
#if ESP_IDF_VERSION_MAJOR == 5
        const mbedtls_ecp_group_id group = mbedtls_ecp_keypair_get_group_id(mbedtls_pk_ec(key));
#else
        const mbedtls_ecp_group_id group = mbedtls_pk_ec(key)->grp.id;
#endif
        if (group != MBEDTLS_ECP_DP_SECP256R1) ret = MBEDTLS_ERR_PK_TYPE_MISMATCH;
    }
#if ESP_IDF_VERSION_MAJOR == 5
    if (ret == 0) ret = mbedtls_pk_check_pair(&cert.pk, &key, random_bytes, NULL);
#else
    if (ret == 0) ret = mbedtls_pk_check_pair(&cert.pk, &key);
#endif
#endif
    mbedtls_x509_crt_free(&cert);
    mbedtls_pk_free(&key);
    return ret;
}

static int generate_ec_key(mbedtls_pk_context *key)
{
#if ESP_IDF_VERSION_MAJOR >= 6
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&attrs, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attrs, 256);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_EXPORT | PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attrs, PSA_ALG_ECDSA(PSA_ALG_SHA_256));

    int ret = psa_crypto_init();
    if (ret != PSA_SUCCESS) return ret;
    ret = psa_generate_key(&attrs, &key_id);
    if (ret != 0) return ret;
    ret = mbedtls_pk_copy_from_psa(key_id, key);
    int destroy = psa_destroy_key(key_id);
    return ret == 0 ? destroy : ret;
#else
    int ret = mbedtls_pk_setup(key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (ret == 0) {
        ret = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(*key),
                                  random_bytes, NULL);
    }
    return ret;
#endif
}

static int set_random_serial(mbedtls_x509write_cert *writer)
{
    uint8_t serial[16];
#if ESP_IDF_VERSION_MAJOR >= 6
    int ret = psa_generate_random(serial, sizeof(serial));
    if (ret != 0) return ret;
#else
    esp_fill_random(serial, sizeof(serial));
#endif
    serial[0] = (serial[0] & 0x7f) | 1;
#if ESP_IDF_VERSION_MAJOR >= 5
    return mbedtls_x509write_crt_set_serial_raw(writer, serial, sizeof(serial));
#else
    mbedtls_mpi value;
    mbedtls_mpi_init(&value);
    int ret = mbedtls_mpi_read_binary(&value, serial, sizeof(serial));
    if (ret == 0) ret = mbedtls_x509write_crt_set_serial(writer, &value);
    mbedtls_mpi_free(&value);
    return ret;
#endif
}

int obs_tls_generate_ec(obs_tls_ec_identity *id, const char *not_before,
                         const char *not_after, const uint8_t ap_ipv4[4])
{
    if (!id) return MBEDTLS_ERR_PK_BAD_INPUT_DATA;
    obs_tls_clear_ec(id);
    if (!not_before || !not_after || !ap_ipv4) return MBEDTLS_ERR_PK_BAD_INPUT_DATA;

    mbedtls_pk_context key;
    mbedtls_x509write_cert writer;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&writer);
    int ret = generate_ec_key(&key);
    if (ret != 0) goto cleanup;

    ret = mbedtls_pk_write_key_der(&key, id->key, sizeof(id->key));
    if (ret < 0) goto cleanup;
    id->key_len = ret;
    memmove(id->key, id->key + sizeof(id->key) - id->key_len, id->key_len);
    mbedtls_platform_zeroize(id->key + id->key_len, sizeof(id->key) - id->key_len);

    mbedtls_x509write_crt_set_md_alg(&writer, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer, &key);
    mbedtls_x509write_crt_set_issuer_key(&writer, &key);
    // DER SEQUENCE containing dNSName [2] and iPAddress [7].
    uint8_t san[] = {0x30, 17, 0x82, 9, 'o', 'b', 's', '.', 'l', 'o', 'c', 'a', 'l',
                     0x87, 4, 0, 0, 0, 0};
    memcpy(san + sizeof(san) - 4, ap_ipv4, 4);
    // DER SEQUENCE containing id-kp-serverAuth (1.3.6.1.5.5.7.3.1).
    const uint8_t eku[] = {0x30, 10, 0x06, 8, 0x2b, 6, 1, 5, 5, 7, 3, 1};
    ret = set_random_serial(&writer);
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_subject_name(&writer, "CN=obs.local");
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_issuer_name(&writer, "CN=obs.local");
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_validity(&writer, not_before, not_after);
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_basic_constraints(&writer, 0, -1);
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_key_usage(&writer, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_extension(&writer, MBEDTLS_OID_SUBJECT_ALT_NAME,
              MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME), 0, san, sizeof(san));
    if (ret != 0) goto cleanup;
    ret = mbedtls_x509write_crt_set_extension(&writer, MBEDTLS_OID_EXTENDED_KEY_USAGE,
              MBEDTLS_OID_SIZE(MBEDTLS_OID_EXTENDED_KEY_USAGE), 0, eku, sizeof(eku));
    if (ret != 0) goto cleanup;
#if ESP_IDF_VERSION_MAJOR >= 6
    ret = mbedtls_x509write_crt_der(&writer, id->cert, sizeof(id->cert));
#else
    ret = mbedtls_x509write_crt_der(&writer, id->cert, sizeof(id->cert), random_bytes, NULL);
#endif
    if (ret < 0) {
        goto cleanup;
    }
    id->cert_len = ret;
    memmove(id->cert, id->cert + sizeof(id->cert) - id->cert_len, id->cert_len);
    ret = obs_tls_check_pair(id->key, id->key_len, id->cert, id->cert_len, false);

cleanup:
    mbedtls_x509write_crt_free(&writer);
    mbedtls_pk_free(&key);
    if (ret != 0) obs_tls_clear_ec(id);
    return ret;
}

void obs_tls_clear_ec(obs_tls_ec_identity *id)
{
    mbedtls_platform_zeroize(id, sizeof(*id));
}
