#pragma once
#include "Arduino.h"
namespace fs {
struct File {
  std::string *data;
  bool full = false;
  size_t offset = 0;
  explicit operator bool() const { return data != nullptr; }
  size_t size() const { return data->size(); }
  size_t write(const uint8_t *p, size_t n) {
    if (full && size() >= 16) return 0;
    data->append(reinterpret_cast<const char *>(p), n);
    return n;
  }
  size_t write(uint8_t c) { return write(&c, 1); }
  int read() { return offset < size() ? (*data)[offset++] : -1; }
  void close() {}
};
}
using fs::File;
