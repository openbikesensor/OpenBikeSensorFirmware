#ifndef OBS_CONFIG_HTTP_H
#define OBS_CONFIG_HTTP_H

#include <Arduino.h>
#include <IPAddress.h>
#include <esp_http_server.h>
#include <vector>
#include "httpForms.h"

namespace obshttp {

using Fields = std::vector<std::pair<String, String>>;

class Request {
public:
  explicit Request(httpd_req_t *req) : req(req), remaining(req->content_len) {}
  bool isOnListener(httpd_handle_t listener) const { return req->handle == listener; }
  String header(const char *name) const;
  IPAddress clientIp() const;
  String basicPassword() const;
  String query(const String &name, const String &fallback) const;
  bool readForm();
  bool upload(const Sink &sink);
  Fields fields;
private:
  httpd_req_t *req;
  size_t remaining;
  int receive(uint8_t *data, size_t capacity);
};

// ESP-IDF retains header pointers until the first send. Keep all values
// alive for the entire request, including redirects with an empty body.
class Response : public Print {
public:
  explicit Response(httpd_req_t *req);
  void setHeader(const char *name, const String &value);
  void setStatusCode(int code);
  void setStatusText(const String &text);
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t *bytes, size_t count) override;
  esp_err_t finalize();
private:
  httpd_req_t *req;
  String status, type;
  String headers[4];
  unsigned used = 0;
  int code = 200;
  bool started = false, done = false;
  esp_err_t result = ESP_OK;
};

} // namespace obshttp
#endif
