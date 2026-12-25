#pragma once
#include <string>

#define log_d(...)
#define log_i(...)
#define log_w(...)
#define ESP_LOG_BUFFER_HEXDUMP(...)
#define WIFI_AUTH_OPEN 0

static struct {
  void scanDelete() {}
  int scanNetworks() { return 0; }
  std::string SSID(int) { return {}; }
  int RSSI(int) { return 0; }
  int encryptionType(int) { return 0; }
} WiFi;

inline std::string String(int n) { return std::to_string(n); }
