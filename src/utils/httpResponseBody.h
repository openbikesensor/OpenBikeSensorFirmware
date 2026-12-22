#pragma once

#include <Print.h>
#include <esp_http_server.h>
#include <memory>

namespace obshttp {

void setTimeout(httpd_req_t *req, unsigned seconds);
constexpr unsigned transferTimeout = 10;

// A complete payload can go straight to IDF. For Print producers, defer the
// choice of fixed length vs chunked until the first flush or large write.
class ResponseBody : public Print {
public:
  explicit ResponseBody(httpd_req_t *request) : req(request) {}
  // Use for producers with their own buffers or immediate progress output.
  void unbuffered() {
    flush();
    buffer.reset();
    capacity = 0;
  }
  esp_err_t send(const char *data, size_t count);
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t *bytes, size_t count) override;
  void flush() override;
  esp_err_t finalize();

protected:
  httpd_req_t *req;
  bool started = false;
  esp_err_t result = ESP_OK;

private:
  size_t capacity = 512;
  std::unique_ptr<char[]> buffer;
  size_t buffered = 0;
  bool chunked = false, done = false;
  void transmit(const char *data, size_t count, bool asChunk);
};

} // namespace obshttp
