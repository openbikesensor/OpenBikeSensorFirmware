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
  // Allow the largest app partition (3.5 MiB) plus multipart overhead.
  if (remaining > 4 * 1024 * 1024) return false;
  return readUpload(header("Content-Type").c_str(),
                    [this](uint8_t *data, size_t capacity) { return receive(data, capacity); }, sink);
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

} // namespace obshttp
