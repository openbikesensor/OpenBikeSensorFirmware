#include "httpResponseBody.h"

#include <cstring>
#include <new>

namespace obshttp {

esp_err_t ResponseBody::send(const char *data, size_t count) {
  if (result != ESP_OK) return result;
  if (started) return ESP_ERR_INVALID_STATE;
  started = done = true;
  transmit(data, count, false);
  return result;
}

void ResponseBody::transmit(const char *data, size_t count, bool asChunk) {
  // Time the network write only. Portal uploads can take minutes between writes.
  chunked = asChunk;
  obshttp::setTimeout(req, transferTimeout);
  result = asChunk ? httpd_resp_send_chunk(req, data, count) : httpd_resp_send(req, data, count);
  obshttp::setTimeout(req, 0);
  if (result != ESP_OK) setWriteError();
}

void ResponseBody::flush() {
  if (buffered && result == ESP_OK && !done) {
    transmit(buffer.get(), buffered, true);
    buffered = 0;
  }
}

size_t ResponseBody::write(const uint8_t *bytes, size_t count) {
  if (result != ESP_OK || !count || done) return 0;
  started = true;
  if (count > capacity - buffered) flush();
  if (result != ESP_OK) return 0;

  // SD blocks and other large writes bypass the buffer. A failed allocation
  // degrades to direct chunks for the remainder of this response.
  if (count < capacity && !buffer) {
    buffer.reset(new (std::nothrow) char[capacity]);
    if (!buffer) capacity = 0;
  }
  if (count >= capacity) {
    transmit(reinterpret_cast<const char *>(bytes), count, true);
  } else {
    memcpy(buffer.get() + buffered, bytes, count);
    buffered += count;
  }
  return result == ESP_OK ? count : 0;
}

esp_err_t ResponseBody::finalize() {
  if (done || result != ESP_OK) return result;
  if (chunked) {
    flush();
    if (result == ESP_OK) transmit(nullptr, 0, true);
  } else {
    transmit(buffered ? buffer.get() : "", buffered, false);
  }
  started = done = true;
  return result;
}

} // namespace obshttp
