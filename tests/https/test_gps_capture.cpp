// SPDX-License-Identifier: LGPL-3.0-or-later
#include "gpsCapture.h"
#include <cassert>
#include <vector>

struct CaptureSink : Print {
  std::vector<uint8_t> data;
  size_t write(uint8_t value) override { data.push_back(value); return 1; }
  size_t write(const uint8_t *bytes, size_t count) override {
    data.insert(data.end(), bytes, bytes + count);
    return count;
  }
};

int main() {
  GpsCapture capture;
  CaptureSink sink;
  assert(!capture.active());
  assert(capture.start());
  for (int i = 0; i < 8195; ++i) capture.push(i);
  capture.drain(sink);
  assert(sink.data.size() == 8200);
  assert(sink.data[0] == 3 && sink.data[4] == 3);
  for (int i = 0; i < 8192; ++i) assert(sink.data[8+i] == uint8_t(i+3));
  sink.data.clear();
  capture.drain(sink);
  assert(sink.data.size() == 8 && sink.data[1] == 32);
  nowMs += 8000;
  assert(!capture.active());
  nowMs = UINT32_MAX - 1000;
  assert(capture.start());
  for (int i = 0; i < 11; ++i) {
    nowMs += 5000;
    assert(capture.active());
    capture.drain(sink);
  }
  nowMs += 5000;
  assert(!capture.active());
  assert(capture.start());
  assert(!capture.start(301));
  assert(capture.start(300));
  for (int i = 0; i < 59; ++i) {
    nowMs += 5000;
    assert(capture.active());
    capture.drain(sink);
  }
  nowMs += 5000;
  assert(!capture.active());
  assert(capture.start());
  assert(capture.start(0));
  for (int i = 0; i < 80; ++i) {
    nowMs += 5000;
    assert(capture.active());
    capture.drain(sink);
  }
  nowMs += 8000;
  assert(!capture.active());
  assert(capture.start(0));
  ESP.freeBytes = 10000;
  assert(!capture.active());
  assert(!capture.start());
}
