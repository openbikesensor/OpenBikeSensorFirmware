#ifndef OBS_CONFIG_HTTP_H
#define OBS_CONFIG_HTTP_H

#include <Arduino.h>
#include <IPAddress.h>
#include <esp_http_server.h>
#include <vector>
#include "httpForms.h"
#include "httpResponseBody.h"

namespace obshttp {

constexpr unsigned headerTimeout = 5;
esp_err_t startTimeouts(httpd_config_t &plain, httpd_config_t &secure);
void stopTimeouts();

using Fields = std::vector<std::pair<String, String>>;

struct Body {
  enum Kind { None, Form, Multipart } kind;
  size_t limit; // Encoded form bytes or uploaded file bytes.
};

class Request {
public:
  explicit Request(httpd_req_t *req) : req(req), remaining(req->content_len) {}
  bool isOnListener(httpd_handle_t listener) const { return req->handle == listener; }
  // Borrowed from IDF until the first response write. Missing fields return nullptr.
  const char *headerView(const char *name) const;
  String header(const char *name) const;
  IPAddress clientIp() const;
  String basicPassword() const;
  String query(const String &name, const String &fallback) const;
  bool complete() const { return remaining == 0; }
  // Return zero on success or an HTTP error status.
  int prepare(Body body);
  int upload(const Sink &sink);
  Fields fields;
private:
  httpd_req_t *req;
  size_t remaining;
  size_t uploadLimit = 0;
  bool readForm();
  int receive(uint8_t *data, size_t capacity);
};

// ESP-IDF retains header pointers until the first send. Keep all values
// alive for the entire request, including redirects with an empty body.
class Response : public ResponseBody {
public:
  explicit Response(httpd_req_t *req);
  void setHeader(const char *name, const String &value);
  void setStatusCode(int code);
  esp_err_t error(int code);
private:
  String type;
  String headers[6];
  unsigned used = 0;
};

} // namespace obshttp
#endif
