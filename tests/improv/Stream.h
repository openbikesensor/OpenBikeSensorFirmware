#pragma once
#include <stddef.h>
#include <cstdint>
#include <vector>
#include <deque>
#include <string>

struct Stream {
  std::vector<std::vector<uint8_t>> frames;
  std::deque<uint8_t> input;
  bool failNextRead = false;
  void feed(const std::string &text) { input.insert(input.end(), text.begin(), text.end()); }
  void feed(const std::vector<uint8_t> &data) { input.insert(input.end(), data.begin(), data.end()); }
  int available() { return input.size(); }
  int peek() { return input.empty() ? -1 : input.front(); }
  int read() {
    if (failNextRead) {
      failNextRead = false;
      return -1;
    }
    int c = peek();
    if (c >= 0) input.pop_front();
    return c;
  }
  void flush() {}
  void write(const uint8_t *data, size_t size) {
    frames.emplace_back(data, data + size);
  }
};
