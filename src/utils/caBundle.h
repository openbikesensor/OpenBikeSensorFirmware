#pragma once

#include <WiFiClientSecure.h>

// PlatformIO exports the bounds of the bundle embedded by board_build.embed_files.
extern const uint8_t x509_crt_bundle_start[] asm("_binary_src_truststore_x509_crt_bundle_start");
extern const uint8_t x509_crt_bundle_end[] asm("_binary_src_truststore_x509_crt_bundle_end");

inline void setObsCaBundle(WiFiClientSecure &client) {
  const size_t size = reinterpret_cast<uintptr_t>(x509_crt_bundle_end)
                    - reinterpret_cast<uintptr_t>(x509_crt_bundle_start);
  client.setCACertBundle(x509_crt_bundle_start, size);
}
