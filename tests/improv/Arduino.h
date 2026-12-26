#pragma once
#include <cstdint>
#include <string>
#include <cstring>

#define log_d(...)
#define log_i(...)
#define log_w(...)
#define log_e(...)

struct String : std::string {
  using std::string::string;
  String(const char *s) : std::string(s ? s : "") {}
  size_t write(const uint8_t *p, size_t n) { append(reinterpret_cast<const char *>(p), n); return n; }
  size_t write(uint8_t c) { return write(&c, 1); }
  String(const std::string &s) : std::string(s) {}
  explicit String(int n, int = 10) : std::string(std::to_string(n)) {}
  bool isEmpty() const { return empty(); }
  bool equals(const String &s) const { return *this == s; }
  explicit operator bool() const { return !empty(); }
};

inline struct { uint64_t getEfuseMac() { return 1; } } ESP;

#include <ArduinoJson.h>
inline void convertFromJson(JsonVariantConst v, String &s) { s = v.as<std::string>(); }
