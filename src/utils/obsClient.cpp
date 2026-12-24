// SPDX-License-Identifier: LGPL-3.0-or-later
#include "obsClient.h"
#include <esp_crt_bundle.h>
#include <WiFi.h>
#include <esp_tls_errors.h>

void ObsClient::close() {
  if (handle) esp_http_client_cleanup(handle);
  handle = nullptr;
}
ObsClient::~ObsClient() { close(); }

esp_err_t ObsClient::event(esp_http_client_event_t *e) {
  if (e->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
  auto &client = *static_cast<ObsClient *>(e->user_data);
  if (!strcasecmp(e->header_key, "location")) client.location = e->header_value;
  if (!strcasecmp(e->header_key, "last-modified")) client.lastModified = e->header_value;
  return ESP_OK;
}

bool ObsClient::open(const String &url, const String &agent, int timeout, int bodySize,
                     const String &authorization, const String &type, const String &ifModifiedSince) {
  close();
  location.clear();
  lastModified.clear();
  status = 0;
  error = "network";
  if (WiFi.status() != WL_CONNECTED) return false;
  error = "url";
  if (!url.startsWith("https://") || url.indexOf('\r') >= 0 || url.indexOf('\n') >= 0) return false;
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.user_agent = agent.c_str();
  cfg.timeout_ms = timeout;
  cfg.disable_auto_redirect = true;
  cfg.user_data = this;
  cfg.event_handler = event;
  cfg.buffer_size_tx = 2048; // signed GitHub redirect URLs
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  error = "tls";
  handle = esp_http_client_init(&cfg);
  if (!handle) return false;
  if (bodySize && (esp_http_client_set_method(handle, HTTP_METHOD_POST) != ESP_OK ||
      esp_http_client_set_header(handle, "Authorization", authorization.c_str()) != ESP_OK ||
      esp_http_client_set_header(handle, "Content-Type", type.c_str()) != ESP_OK)) return false;
  if (!ifModifiedSince.isEmpty() &&
      esp_http_client_set_header(handle, "If-Modified-Since", ifModifiedSince.c_str()) != ESP_OK) return false;
  const auto result = esp_http_client_open(handle, bodySize);
  if (result != ESP_OK) {
    int code = 0, flags = 0;
    const auto cause = esp_http_client_get_and_clear_last_tls_error(handle, &code, &flags);
    if (cause == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) error = "dns";
    else if (result == ESP_ERR_TIMEOUT || esp_http_client_get_errno(handle) == ETIMEDOUT) error = "timeout";
    else if (!flags && !code) error = "network";
    return false;
  }
  error.clear();
  return true;
}

bool ObsClient::headers() {
  if (esp_http_client_fetch_headers(handle) < 0) {
    error = "timeout";
    return false;
  }
  status = esp_http_client_get_status_code(handle);
  return true;
}

bool ObsClient::write(const char *data, size_t count) {
  while (count) {
    int written = esp_http_client_write(handle, data, count);
    if (written <= 0) return false;
    count -= written;
    data += written;
  }
  return true;
}

bool ObsClient::download(const String &url, const String &agent, size_t limit,
                         const std::function<bool(uint8_t *, size_t, size_t)> &sink,
                         const String &ifModifiedSince) {
  String next = url;
  for (int redirects = 0; redirects <= 5; ++redirects) {
    if (!open(next, agent, 15000, 0, "", "", ifModifiedSince) || !headers()) return false;
    if (status == 200) break;
    if (status == 304 && !ifModifiedSince.isEmpty()) return true;
    if (status < 300 || status >= 400 || !location.startsWith("https://") || redirects == 5) {
      error = "HTTP " + String(status);
      return false;
    }
    next = location;
  }
  const int64_t expected = esp_http_client_is_chunked_response(handle) ? -1 : esp_http_client_get_content_length(handle);
  error = "size";
  if (expected == 0 || expected > int64_t(limit)) return false;
  uint8_t bytes[1024];
  size_t total = 0;
  while (expected < 0 || total < expected) {
    int n = esp_http_client_read(handle, reinterpret_cast<char *>(bytes), sizeof(bytes));
    if (n <= 0) break;
    total += n;
    if (total > limit) return false;
    if (!sink(bytes, n, expected > 0 ? expected : 0)) {
      error = "storage";
      return false;
    }
  }
  if (!total || (expected > 0 && total != expected) ||
      !esp_http_client_is_complete_data_received(handle)) {
    error = "incomplete";
    return false;
  }
  error.clear();
  return true;
}
