#pragma once

#include <cstddef>

namespace obshttp {

// The payload and quoted ETag describe the gzip representation in flash.
// Use size, never strlen(data), when sending the compressed bytes.
struct Asset {
  const char *path;
  const char *data;
  size_t size;
  const char *contentType;
  const char *etag;
  const char *cacheControl;
};

const Asset *findAsset(const char *path, size_t length);
bool acceptsGzip(const char *value);
bool matchesETag(const char *value, const char *etag);

} // namespace obshttp
