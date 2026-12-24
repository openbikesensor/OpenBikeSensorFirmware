// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <Arduino.h>
#include <esp_http_client.h>

// Synchronous, one transfer at a time under the server lock or with listeners stopped.
class ObsClient {
public:
  ObsClient() = default;
  ObsClient(const ObsClient &) = delete;
  ~ObsClient();
  bool open(const String &url, const String &agent, int timeout, int bodySize = 0,
            const String &authorization = "", const String &type = "",
            const String &ifModifiedSince = "");
  bool headers();
  bool write(const char *data, size_t count);
  using Sink = std::function<bool(const uint8_t *, size_t, size_t)>;
  bool download(const String &url, const String &agent, size_t limit,
                const Sink &sink,
                const String &ifModifiedSince = "");
  esp_http_client_handle_t handle = nullptr;
  String location;
  String lastModified;
  String error;
  int status = 0;
private:
  void close();
  static esp_err_t event(esp_http_client_event_t *event);
};
