#include "httpAssets.h"

#include <cassert>
#include <cstring>

using namespace obshttp;

int main() {
  const Asset *page = findAsset("/ui-demo/?a=1", strlen("/ui-demo/"));
  assert(page && page->size > 2 && !memcmp(page->data, "\x1f\x8b", 2));
  const Asset *preview = findAsset("/ui/", 4);
  assert(preview && preview->size > 2 && !memcmp(preview->data, "\x1f\x8b", 2));
  assert(!strcmp(preview->cacheControl, "private, no-cache"));
  assert(findAsset("/", 1) == preview);
  assert(findAsset("/?a=1", 1) == preview);
  assert(!findAsset("/legacy/", 8));
  assert(!findAsset("/ui/extra", 9));
  assert(!findAsset("/ui-demo", strlen("/ui-demo")));
  assert(!findAsset("/ui-demo/extra", strlen("/ui-demo/extra")));

  assert(acceptsGzip(nullptr));
  assert(!acceptsGzip(""));
  assert(!acceptsGzip("br, gzip2, deflate"));
  assert(acceptsGzip("br, GZip, deflate"));
  assert(acceptsGzip("gzip ; Q=1.000"));
  assert(acceptsGzip("gzip; q=0.001"));
  assert(acceptsGzip("gzip;q=0.010, br"));
  assert(acceptsGzip("gzip;q=1."));
  assert(!acceptsGzip("gzip;q=1.001"));
  assert(!acceptsGzip("gzip;q=1.0000"));
  assert(!acceptsGzip("gzip;q=0.0001"));
  assert(!acceptsGzip("gzip;q=0.5x"));
  assert(acceptsGzip("br, *;q=0.3"));
  assert(!acceptsGzip(" *;q=0"));
  assert(!acceptsGzip("*, gzip; q=0"));
  assert(!acceptsGzip("gzip;q=0.000, *"));
  assert(acceptsGzip("*;q=0, gzip"));
  assert(!acceptsGzip("gzip;q=bad"));

  assert(matchesETag(page->etag, page->etag));
  const char *tag = "\"abc\"";
  assert(matchesETag(" * ", tag));
  assert(matchesETag("\"x,y\", W/\"abc\" , \"z\"", tag));
  assert(!matchesETag(nullptr, tag));
  assert(!matchesETag("", tag));
  assert(!matchesETag("\"ABC\", \"abcd\"", tag));
  assert(!matchesETag("\"abc\"extra", tag));
  assert(!matchesETag("W/\"abc", tag));
}
