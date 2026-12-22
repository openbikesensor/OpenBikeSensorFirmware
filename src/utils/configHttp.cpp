#include "configHttp.h"

#include <algorithm>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include <mbedtls/base64.h>
#include <memory>
#include <mutex>
#include <new>
#include <unistd.h>

namespace obshttp {

namespace {
// A socket timeout alone never fires while bytes keep trickling in. Interrupt
// blocked I/O independently of the server task and its shared state lock.
std::mutex deadlineMutex;
int64_t deadlines[CONFIG_LWIP_MAX_SOCKETS];
esp_timer_handle_t timer;

void setDeadline(int fd, unsigned seconds) {
  std::lock_guard<std::mutex> lock(deadlineMutex);
  if (fd < LWIP_SOCKET_OFFSET || fd >= LWIP_SOCKET_OFFSET + CONFIG_LWIP_MAX_SOCKETS) return;
  deadlines[fd - LWIP_SOCKET_OFFSET] = seconds ? esp_timer_get_time() + seconds * 1000000LL : 0;
}

void expireSockets(void *) {
  std::lock_guard<std::mutex> lock(deadlineMutex);
  const auto now = esp_timer_get_time();
  for (int i = 0; i < CONFIG_LWIP_MAX_SOCKETS; ++i) {
    if (deadlines[i] && deadlines[i] <= now) {
      // Only HTTPD closes descriptors. Serialize with close_fn so a recycled
      // descriptor can never be shut down by an old timeout.
      deadlines[i] = 0;
      shutdown(LWIP_SOCKET_OFFSET + i, SHUT_RDWR);
    }
  }
}
} // namespace

esp_err_t startTimeouts(httpd_config_t &plain, httpd_config_t &secure) {
  for (auto *config : {&plain, &secure}) {
    config->recv_wait_timeout = config->send_wait_timeout = 3;
    config->open_fn = [](httpd_handle_t, int fd) -> esp_err_t {
      setDeadline(fd, headerTimeout); // Includes the wait for the first request after TLS.
      return ESP_OK;
    };
    config->close_fn = [](httpd_handle_t, int fd) {
      setDeadline(fd, 0);
      close(fd);
    };
  }
  const esp_timer_create_args_t args = {expireSockets, nullptr, ESP_TIMER_TASK, "httpTimeout"};
  esp_err_t result = esp_timer_create(&args, &timer);
  return result == ESP_OK ? esp_timer_start_periodic(timer, 500000) : result;
}

void stopTimeouts() {
  if (timer) {
    esp_timer_stop(timer);
    esp_timer_delete(timer);
    timer = nullptr;
  }
}

void setTimeout(httpd_req_t *req, unsigned seconds) {
  setDeadline(httpd_req_to_sockfd(req), seconds);
}

const char *Request::headerView(const char *name) const {
  const char *value = nullptr;
  size_t length = 0;
  return httpd_req_get_hdr_value_str_ptr(req, name, &value, &length) == ESP_OK ? value : nullptr;
}

String Request::header(const char *name) const {
  const char *value = headerView(name);
  return value ? String(value) : String();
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
  if (remaining == req->content_len) setTimeout(req, transferTimeout);
  int count = httpd_req_recv(req, reinterpret_cast<char *>(data), std::min(capacity, remaining));
  if (count <= 0) return -1;
  // Renew only after a full 4 KiB of progress, even across short reads.
  const size_t received = req->content_len - remaining;
  remaining -= count;
  if (!remaining) setTimeout(req, 0);
  else if (received / 4096 != (received + count) / 4096) setTimeout(req, transferTimeout);
  return count;
}

int Request::prepare(Body body) {
  if (body.kind == Body::None) return remaining ? 400 : 0;
  // Bound the multipart envelope too, before a handler opens files or starts OTA.
  const size_t overhead = body.kind == Body::Multipart ? 4096 : 0;
  if (remaining > body.limit + overhead) return 413;

  const char *contentType = headerView("Content-Type");
  String type = contentType ? contentType : "";
  const int separator = type.indexOf(';');
  if (separator >= 0) type.remove(separator);
  type.trim();
  if (body.kind == Body::Multipart) {
    if (!type.equalsIgnoreCase("multipart/form-data")) return 415;
    if (!remaining || separator < 0) return 400;
    uploadLimit = body.limit;
    return 0;
  }
  // Existing clients also submit URL-encoded fields without a Content-Type.
  if (contentType && !type.equalsIgnoreCase("application/x-www-form-urlencoded")) return 415;
  return readForm() ? 0 : 400;
}

bool Request::readForm() {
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

int Request::upload(const Sink &sink) {
  const char *contentType = headerView("Content-Type");
  if (!uploadLimit || !contentType) return 400;
  int error = 0;
  const bool received = readUpload(contentType,
    [this](uint8_t *data, size_t capacity) { return receive(data, capacity); },
    [this, &sink, &error](const uint8_t *data, size_t count) {
      if (count > uploadLimit) error = 413;
      else if (!sink(data, count)) error = 500;
      else uploadLimit -= count;
      return error == 0;
    });
  if (received) return 0;
  return error ? error : 400;
}

Response::Response(httpd_req_t *req) : ResponseBody(req) {}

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

static const char *statusLine(int code) {
  switch (code) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 204: return "204 No Content";
    case 302: return "302 Found";
    case 303: return "303 See Other";
    case 304: return "304 Not Modified";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 406: return "406 Not Acceptable";
    case 408: return "408 Request Timeout";
    case 409: return "409 Conflict";
    case 413: return "413 Content Too Large";
    case 415: return "415 Unsupported Media Type";
    case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
  }
}

void Response::setStatusCode(int code) {
  if (!started && result == ESP_OK) result = httpd_resp_set_status(req, statusLine(code));
}

esp_err_t Response::error(int code) {
  setStatusCode(code);
  setHeader("Content-Type", "text/plain");
  const char *message = code == 401 ? "401: See OBS display" : statusLine(code);
  return send(req->method == HTTP_HEAD ? nullptr : message, strlen(message));
}

} // namespace obshttp
