// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayPreview.h"
#include "displayUpdate.h"
#include <U8g2lib.h>
#include <array>
#include <cassert>
#include <cstring>
#include <cstdio>

using namespace display;
static U8G2 screen;
static int bytes, transactions;

static uint8_t countBytes(u8x8_t *, uint8_t message, uint8_t count, void *) {
  if (message == U8X8_MSG_BYTE_SEND) bytes += count;
  if (message == U8X8_MSG_BYTE_END_TRANSFER) ++transactions;
  return 1;
}

// Replay only the planned tile spans into a simulated device.
static void checkUpdates(unsigned options) {
  MeasurementData d{}, old{};
  d.options = options;
  DirtyTiles dirty;
  std::array<uint8_t, 1024> device{};
  screen.clearBuffer();
  for (int i = 0; i < 80; ++i) {
    d.distance = i % 4 ? 100 + i : MAX_SENSOR_VALUE;
    d.right = i % 3 ? 230 : MAX_SENSOR_VALUE;
    d.rawLeft = 100 + i;
    d.rawRight = 260 - i;
    d.rate = 15 + i % 3;
    d.insidePrivacyArea = i % 2;
    d.speed = i % 2 ? -1 : 42;
    d.satellites = i % 20;
    d.battery = i % 7 ? 100 - i : -1;
    d.temperature = i % 5 ? i - 30 : INT16_MIN;
    d.confirmed = 50 + i;
    d.pressed = 120 - i;
    drawMeasurement(screen, dirty, d, i ? &old : nullptr);
    dirty.forEachSpan([&](unsigned x, unsigned y, unsigned width) {
      auto offset = 128 * y + x * 8;
      memcpy(device.data() + offset, screen.getBufferPtr() + offset, width * 8);
    });
    dirty.clear();
    drawMeasurement(screen, dirty, d, &d);
    assert(dirty.empty());
    screen.clearBuffer();
    drawMeasurement(screen, dirty, d, nullptr);
    assert(!memcmp(device.data(), screen.getBufferPtr(), device.size()));
    dirty.clear();
    old = d;
  }
}

// Render each distinct option combination through both the web preview and
// the riding renderer. Export fixtures for the local web server on request.
static void checkPreview(const char *directory) {
  for (unsigned bits = 0; bits < 1024; ++bits) {
    if (bits & (DisplaySwapSensors | DisplayFlip | DisplayInvert)) continue;
    const auto data = previewData(bits);
    DirtyTiles dirty;
    screen.clearBuffer();
    drawMeasurement(screen, dirty, data, nullptr);
    std::array<uint8_t, 1024> expected;
    memcpy(expected.data(), screen.getBufferPtr(), expected.size());
    memset(screen.getBufferPtr(), 0x55, expected.size());
    size_t offset = 0;
    assert(writePreview(data, [&](const uint8_t *row, size_t count) {
      assert(count == 128 && offset + count <= expected.size());
      assert(!memcmp(row, expected.data() + offset, count));
      offset += count;
      return true;
    }));
    assert(offset == expected.size());
    for (size_t i = 0; i < offset; ++i) assert(screen.getBufferPtr()[i] == 0x55);
    if (directory) {
      char path[1024];
      assert(snprintf(path, sizeof(path), "%s/%u.bin", directory, bits) < int(sizeof(path)));
      auto file = fopen(path, "wb");
      assert(file && fwrite(expected.data(), 1, offset, file) == offset);
      assert(!fclose(file));
    }
  }
  int calls = 0;
  assert(!writePreview(previewData(16), [&](const uint8_t *, size_t) { return ++calls < 2; }));
  assert(calls == 2 && bytes == 0 && transactions == 0);
}

int main(int argc, char **argv) {
  u8g2_Setup_ssd1306_i2c_128x64_noname_f(screen.getU8g2(), U8G2_R0, countBytes, u8x8_dummy_cb);
  screen.setFontPosTop();
  screen.setFontMode(1);
  screen.setDrawColor(1);
  checkPreview(argc > 1 ? argv[1] : nullptr);
  for (unsigned layout : {int(DisplaySimple), DisplayLeft | DisplayRight}) {
    for (unsigned row : {0, DisplayDistanceDetail | DisplayNumConfirmed,
                         int(DisplayNumConfirmed), DisplaySatellites | DisplayVelocity}) {
      checkUpdates(layout | row);
    }
  }

  MeasurementData d{};
  d.options = DisplaySimple | DisplayDistanceDetail;
  d.distance = 110;
  d.battery = 83;
  DirtyTiles dirty;
  auto send = [&] {
    bytes = transactions = 0;
    transfer(dirty, [] { screen.updateDisplay(); return true; },
             [](unsigned x, unsigned y, unsigned w) {
               screen.updateDisplayArea(x, y, w, 1);
               return true;
             });
    printf("%d bytes, %d transactions\n", bytes, transactions);
  };
  screen.clearBuffer();
  drawMeasurement(screen, dirty, d, nullptr);
  std::array<uint8_t, 1024> beforeInit;
  memcpy(beforeInit.data(), screen.getBufferPtr(), beforeInit.size());
  screen.initDisplay();
  assert(!memcmp(beforeInit.data(), screen.getBufferPtr(), beforeInit.size()));
  dirty.markAll();
  send();
  assert(bytes == 1120 && transactions == 64);
  MeasurementData hiddenChange = d;
  ++hiddenChange.satellites;
  drawMeasurement(screen, dirty, hiddenChange, &d);
  send();
  assert(bytes == 0 && transactions == 0);
  MeasurementData old = d;
  ++d.distance;
  drawMeasurement(screen, dirty, d, &old);
  send();
  assert(bytes == 450 && transactions == 30);
  ++d.rawLeft;
  drawMeasurement(screen, dirty, d, &old);
  send();
  assert(bytes == 843 && transactions == 51);
  old = d;
  d.battery = 82;
  drawMeasurement(screen, dirty, d, &old);
  dirty.forEachSpan([](unsigned x, unsigned y, unsigned) { assert(x == 13 && y == 0); });
  send();
  assert(bytes == 31 && transactions == 3);
}
