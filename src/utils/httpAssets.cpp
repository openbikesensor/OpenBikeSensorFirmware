#include "httpAssets.h"

#include <cstring>
#include <strings.h>

namespace obshttp {

#include "httpAssets.inc"

const Asset *findAsset(const char *path, size_t length) {
  // Keep old bookmarks and the root on the same bytes and ETag.
  if (length == 1 && path[0] == '/') {
    path = "/ui/";
    length = strlen(path);
  }
  for (const Asset &asset : assets) {
    if (strlen(asset.path) == length && !memcmp(asset.path, path, length)) return &asset;
  }
  return nullptr;
}

static const char *skipSpace(const char *p) {
  return p + strspn(p, " \t");
}

// Only gzip is available, so no need to rank nonzero quality weights.
static bool positiveWeight(const char *p) {
  if (*p != ';') return *p == ',' || !*p;
  p = skipSpace(p + 1);
  if (*p != 'q' && *p != 'Q') return false;
  p = skipSpace(p + 1);
  if (*p != '=') return false;
  p = skipSpace(p + 1);
  if (*p != '0' && *p != '1') return false;
  const bool one = *p == '1';
  ++p;
  bool positive = one;
  if (*p == '.') {
    ++p;
    const size_t digits = strspn(p, "0123456789");
    if (digits > 3) return false;
    const bool nonzeroFraction = strspn(p, "0") < digits;
    if (one && nonzeroFraction) return false;
    positive = one || nonzeroFraction;
    p += digits;
  }
  p = skipSpace(p);
  return positive && (!*p || *p == ',');
}

bool acceptsGzip(const char *value) {
  if (!value) return true;
  bool wildcard = false;
  while (*value) {
    const char *p = skipSpace(value);
    const size_t n = strcspn(p, " \t;,");
    const char *weight = skipSpace(p + n);
    if (n == 4 && !strncasecmp(p, "gzip", n)) return positiveWeight(weight);
    if (n == 1 && *p == '*') wildcard = positiveWeight(weight);
    value = strchr(p, ',');
    if (!value) break;
    ++value;
  }
  return wildcard;
}

bool matchesETag(const char *value, const char *etag) {
  if (!value) return false;
  const char *p = skipSpace(value);
  if (*p == '*') return !*skipSpace(p + 1);
  while (*p) {
    // If-None-Match uses weak comparison. Commas inside quoted tags are data.
    if (!strncmp(p, "W/", 2)) p += 2;
    if (*p != '"') return false;
    const char *end = strchr(p + 1, '"');
    if (!end) return false;
    const char *next = skipSpace(end + 1);
    if (*next && *next != ',') return false;
    const size_t n = end + 1 - p;
    if (strlen(etag) == n && !memcmp(p, etag, n)) return true;
    if (!*next) break;
    p = skipSpace(next + 1);
  }
  return false;
}

} // namespace obshttp
