#pragma once
#include <stddef.h>
#include <cstdint>
#include <vector>

struct Stream {
  std::vector<std::vector<uint8_t>> frames;
  int available() { return 0; }
  int peek() { return -1; }
  int read() { return -1; }
  void flush() {}
  void write(const uint8_t *data, size_t size) {
    frames.emplace_back(data, data + size);
  }
};
