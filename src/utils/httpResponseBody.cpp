#include "httpResponseBody.h"

#include <cstring>
#include <new>

namespace obshttp {

esp_err_t ResponseBody::send(const char *data, size_t count) {
  if (result != ESP_OK) return result;
  if (started) return ESP_ERR_INVALID_STATE;
  started = done = true;
  result = httpd_resp_send(req, data, count);
  if (result != ESP_OK) setWriteError();
  return result;
}

void ResponseBody::chunk(const char *data, size_t count) {
  chunked = true;
  result = httpd_resp_send_chunk(req, data, count);
  if (result != ESP_OK) setWriteError();
}

void ResponseBody::flush() {
  if (buffered && result == ESP_OK && !done) {
    chunk(buffer.get(), buffered);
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
    chunk(reinterpret_cast<const char *>(bytes), count);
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
    if (result == ESP_OK) chunk(nullptr, 0);
  } else {
    result = httpd_resp_send(req, buffered ? buffer.get() : "", buffered);
    if (result != ESP_OK) setWriteError();
  }
  started = done = true;
  return result;
}

} // namespace obshttp
