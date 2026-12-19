#include "configHttp.h"

#include <algorithm>
#include <lwip/sockets.h>
#include <mbedtls/base64.h>
#include <memory>
#include <new>

namespace obshttp {

String Request::header(const char *name) const {
  const size_t length = httpd_req_get_hdr_value_len(req, name);
  if (!length) return {};
  std::unique_ptr<char[]> value(new (std::nothrow) char[length + 1]);
  if (!value || httpd_req_get_hdr_value_str(req, name, value.get(), length + 1) != ESP_OK) return {};
  return String(value.get());
}

String Request::basicPassword() const {
  char encoded[101];
  if (httpd_req_get_hdr_value_str(req, "Authorization", encoded, sizeof(encoded)) != ESP_OK ||
      strncmp(encoded, "Basic ", 6) != 0) return {};
  uint8_t decoded[sizeof(encoded)];
  size_t length = 0;
  if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &length,
                            reinterpret_cast<const uint8_t *>(encoded + 6), strlen(encoded + 6)) != 0 ||
      memchr(decoded, 0, length)) return {};
  decoded[length] = 0;
  const char *user = reinterpret_cast<const char *>(decoded);
  const char *separator = strchr(user, ':');
  return separator && separator != user ? String(separator + 1) : String();
}

IPAddress Request::clientIp() const {
  sockaddr_storage peer{};
  socklen_t length = sizeof(peer);
  if (getpeername(httpd_req_to_sockfd(req), reinterpret_cast<sockaddr *>(&peer), &length) == 0 &&
      peer.ss_family == AF_INET) {
    return IPAddress(reinterpret_cast<const sockaddr_in *>(&peer)->sin_addr.s_addr);
  }
  return {};
}

String Request::query(const String &name, const String &fallback) const {
  const char *query = strchr(req->uri, '?');
  if (!query) return fallback;
  char value[CONFIG_HTTPD_MAX_URI_LEN + 1];
  if (httpd_query_key_value(query + 1, name.c_str(), value, sizeof(value)) != ESP_OK) return fallback;
  std::string decoded(value);
  return decodeFormComponent(decoded) ? String(decoded.c_str()) : fallback;
}

int Request::receive(uint8_t *data, size_t capacity) {
  if (!remaining) return 0;
  int count = httpd_req_recv(req, reinterpret_cast<char *>(data), std::min(capacity, remaining));
  if (count <= 0) return -1;
  remaining -= count;
  return count;
}

bool Request::readForm() {
  // Bound both the encoded data and the number of small String allocations.
  if (remaining > 8192) return false;
  std::unique_ptr<char[]> body(new (std::nothrow) char[remaining + 1]);
  if (!body) return false;
  char *cursor = body.get();
  while (remaining) {
    int count = receive(reinterpret_cast<uint8_t *>(cursor), remaining);
    if (count < 0 || memchr(cursor, 0, count)) return false;
    cursor += count;
  }
  *cursor = 0;
  cursor = body.get();
  while (char *item = strsep(&cursor, "&")) {
    if (!*item) continue;
    if (fields.size() >= 128) return false;
    std::string key(strsep(&item, "="));
    std::string value(item ? item : "");
    if (!decodeFormComponent(key) || !decodeFormComponent(value)) return false;
    fields.emplace_back(key.c_str(), value.c_str());
    if (fields.back().first.length() != key.size() || fields.back().second.length() != value.size()) {
      return false;
    }
  }
  return true;
}

bool Request::upload(const Sink &sink) {
  return readUpload(header("Content-Type").c_str(),
                    [this](uint8_t *data, size_t capacity) { return receive(data, capacity); }, sink);
}

Response::Response(httpd_req_t *req) : req(req) {}

void Response::setHeader(const char *name, const String &value) {
  if (started || result != ESP_OK) return;
  if (value.indexOf('\r') >= 0 || value.indexOf('\n') >= 0) {
    result = ESP_ERR_INVALID_ARG;
  } else if (!strcmp(name, "Content-Type")) {
    type = value;
    result = httpd_resp_set_type(req, type.c_str());
  } else if (used < sizeof(headers) / sizeof(headers[0])) {
    headers[used] = value;
    result = httpd_resp_set_hdr(req, name, headers[used++].c_str());
  } else {
    result = ESP_ERR_NO_MEM;
  }
}

void Response::setStatusCode(int value) {
  code = value;
  switch (code) {
    case 200: return setStatusText("OK");
    case 302: return setStatusText("Found");
    case 400: return setStatusText("Bad Request");
    case 401: return setStatusText("Unauthorized");
    case 404: return setStatusText("Not Found");
    case 503: return setStatusText("Service Unavailable");
    default: return setStatusText("Internal Server Error");
  }
}

void Response::setStatusText(const String &text) {
  if (started || result != ESP_OK || text.indexOf('\r') >= 0 || text.indexOf('\n') >= 0) return;
  status = String(code) + " " + text;
  result = httpd_resp_set_status(req, status.c_str());
}

size_t Response::write(const uint8_t *bytes, size_t count) {
  if (result != ESP_OK || !count || done) return 0;
  started = true;
  result = httpd_resp_send_chunk(req, reinterpret_cast<const char *>(bytes), count);
  return result == ESP_OK ? count : 0;
}

esp_err_t Response::finalize() {
  if (!done && result == ESP_OK) {
    result = started ? httpd_resp_send_chunk(req, nullptr, 0) : httpd_resp_send(req, "", 0);
  }
  done = true;
  return result;
}

} // namespace obshttp
