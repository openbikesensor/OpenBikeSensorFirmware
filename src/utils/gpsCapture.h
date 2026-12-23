// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <Arduino.h>
#include <memory>

// Both producer and consumer run under configServerMutex in server mode.
class GpsCapture {
  static constexpr size_t capacity = 8192;
  std::unique_ptr<uint8_t[]> bytes;
  uint32_t duration = 0;
  uint32_t started = 0;
  uint32_t lastRead = 0;
  uint32_t head = 0;
  uint32_t tail = 0;
  uint32_t lost = 0;
public:
  bool start(unsigned seconds = 60) {
    // Zero disables the duration limit, never the idle or low-memory stop.
    if (seconds > 300) return false;
    duration = seconds * 1000;
    stop();
    if (ESP.getFreeHeap() < capacity + 24576) return false;
    bytes.reset(new (std::nothrow) uint8_t[capacity]);
    started = millis();
    lastRead = started;
    head = 0;
    tail = 0;
    lost = 0;
    return bool(bytes);
  }
  void stop() { bytes.reset(); }
  bool active() {
    if (bytes && ((duration && millis() - started >= duration) || millis() - lastRead >= 8000 ||
                  ESP.getFreeHeap() < 12000)) stop();
    return bool(bytes);
  }
  void push(uint8_t value) {
    if (!bytes) return;
    if (head - tail == capacity) { ++tail; ++lost; }
    bytes[head++ % capacity] = value;
  }
  void drain(Print &out) {
    // Little-endian starting byte index and cumulative dropped bytes.
    lastRead = millis();
    out.write(reinterpret_cast<uint8_t *>(&tail), sizeof(tail));
    out.write(reinterpret_cast<uint8_t *>(&lost), sizeof(lost));
    while (tail != head) {
      size_t n = std::min<size_t>(capacity - tail % capacity, head - tail);
      if (out.write(bytes.get() + tail % capacity, n) != n) break;
      tail += n;
    }
  }
};
extern GpsCapture gpsCapture;
