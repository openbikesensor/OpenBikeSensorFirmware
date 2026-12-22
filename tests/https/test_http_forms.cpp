#include "httpForms.h"

#include <algorithm>
#include <cassert>
#include <cstring>

static bool parse(const std::string &body, size_t chunk, std::string &out, bool fail = false,
                  bool interrupted = false) {
  size_t offset = 0;
  return obshttp::readUpload("multipart/form-data; boundary=\"abc-123\"",
    [&](uint8_t *bytes, size_t capacity) {
      if (interrupted && offset == body.size()) return -1;
      size_t count = std::min({capacity, body.size() - offset, chunk});
      memcpy(bytes, body.data() + offset, count);
      offset += count;
      return int(count);
    },
    [&](const uint8_t *bytes, size_t size) {
      out.append(reinterpret_cast<const char *>(bytes), size);
      return !fail;
    });
}

int main() {
  std::string value = "%2Ftest+name%2B%26%3d%C3%A4";
  assert(obshttp::decodeFormComponent(value) && value == "/test name+&=ä");
  for (std::string invalid : {"%", "%0", "%0Z", "x%00y", "%-1"}) {
    assert(!obshttp::decodeFormComponent(invalid));
  }
  const std::string boundary = "--abc-123";
  const std::string field = boundary + "\r\nContent-Disposition: form-data; name=\"unsafe\"\r\n\r\n0\r\n";
  const std::string header = boundary +
      "\r\nContent-Disposition: form-data; name=\"upload\"; filename=\"firmware.bin\"\r\n"
      "Content-Type: application/octet-stream\r\n\r\n";
  std::string payload(8209, '\0');
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = char(i);
  payload += "\r\n--abc-123X\r\n--abc-12";
  const std::string body = field + header + payload + "\r\n" + boundary + "--";
  for (size_t chunk : {1, 2, 7, 11, 124, 512, 1024, 4096}) {
    std::string out;
    assert(parse(body, chunk, out) && out == payload);
    out.clear();
    assert(parse(body + "\r\n", chunk, out) && out == payload);
    out.clear();
    assert(!parse(body, chunk, out, true));
    // A socket error even after the boundary is not a clean end of body.
    assert(!parse(body, chunk, out, false, true));
    assert(!parse(header + payload, chunk, out, false, true));
    assert(!parse(body.substr(0, body.size() - 1), chunk, out));
    assert(!parse(body + "junk", chunk, out));
    assert(!parse(field + boundary + "--", chunk, out));
    assert(!parse(header + "part\r\n" + body, chunk, out));
    assert(!parse(boundary + "\r\n" + std::string(4096, 'x'), chunk, out));
  }
}
