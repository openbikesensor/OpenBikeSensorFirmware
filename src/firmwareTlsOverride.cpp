// SPDX-License-Identifier: LGPL-3.0-or-later
// The bundled ESP-IDF disables CONFIG_ESP_TLS_INSECURE. Confine the Arduino
// HTTP client to the explicit, per-request certificate override.
#include "Firmware.h"
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

namespace {
class FirmwareStream final : public Stream {
public:
  FirmwareStream(const ObsClient::Sink &sink, size_t limit, size_t expected)
    : sink(sink), remaining(limit), expected(expected) {}

  size_t write(const uint8_t *data, size_t count) override {
    if (count > remaining || !sink(data, count, expected)) {
      setWriteError();
      return 0;
    }
    remaining -= count;
    return count;
  }
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

private:
  const ObsClient::Sink &sink;
  size_t remaining;
  size_t expected;
};
}

bool Firmware::downloadWithTlsOverride(const String &url, size_t limit, const ObsClient::Sink &sink) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setUserAgent(mUserAgent);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setReuse(false);
  http.setTimeout(10000);
  mLastMessage = "network";
  if (!http.begin(client, url) || http.GET() != HTTP_CODE_OK) return false;
  const int expected = http.getSize();
  if (!expected || expected > int(limit)) {
    mLastMessage = "size";
    return false;
  }
  FirmwareStream stream(sink, limit, expected > 0 ? expected : 0);
  const int written = http.writeToStream(&stream);
  if (written <= 0 || (expected > 0 && written != expected)) {
    mLastMessage = "incomplete";
    return false;
  }
  mLastMessage.clear();
  return true;
}
