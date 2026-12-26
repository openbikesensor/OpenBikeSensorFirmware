// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayPreview.h"
#include "displayRide.h"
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
    d.rawLeft = 100 + i;
    d.rawRight = 260 - i;
    d.rate = 15 + i % 3;
    d.insidePrivacyArea = i % 2;
    d.speed = i % 2 ? -1 : 42;
    d.satellites = i % 20;
    d.battery = i % 7 ? 100 - i : -1;
    d.marker = Marker(i % 3);
    d.gps = Reception(i % 6);
    d.shift = i % 9 == 0;
    d.stopped = i % 11 < 2;
    d.confirmed = 50 + i;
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
  for (unsigned n = 0; n < 1024 + 512; ++n) {
    const unsigned bits = n < 1024 ? n : (528 | ((n - 1024) << 10));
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

static void checkRide() {
  static_assert(mode(528) == Mode::Nerd && mode(15) == Mode::Standard && mode(16) == Mode::Minimal);
  Ride ride;
  auto d = previewData(528 | PixelShift);
  constexpr uint32_t start = UINT32_MAX - 500;
  ride.update(d, start, 110);
  assert(d.marker == Marker::Minimum && d.distance == 110);
  ride.confirm(start, 110);
  ride.update(d, start + 200, 135);
  assert(d.marker == Marker::Confirmed && d.distance == 110);
  ride.confirm(start + 300, 135);
  ride.update(d, start + 1100, 144);
  assert(d.marker == Marker::Confirmed && d.distance == 135);
  ride.update(d, start + 1300, 144);
  assert(d.marker == Marker::Minimum && d.distance == 144);
  d.speed = 0;
  ride.update(d, start + 31299, MAX_SENSOR_VALUE);
  assert(!d.stopped && d.marker == Marker::None && d.distance == MAX_SENSOR_VALUE);
  ride.update(d, start + 60000, MAX_SENSOR_VALUE);
  assert(d.stopped && d.shift && d.minutes == 1);
  d.speed = -1;
  ride.update(d, start + 60200, 120);
  assert(!d.stopped);
}

int main(int argc, char **argv) {
  checkRide();
  u8g2_Setup_ssd1306_i2c_128x64_noname_f(screen.getU8g2(), U8G2_R0, countBytes, u8x8_dummy_cb);
  screen.setFontPosTop();
  screen.setFontMode(1);
  screen.setDrawColor(1);
  for (int shift : {0, 1}) {
    MeasurementData wide = previewData(DisplaySimple);
    wide.distance = 888;
    wide.shift = shift;
    DirtyTiles ignored;
    drawMeasurement(screen, ignored, wide, nullptr);
    for (int row = 0; row < 8; ++row) {
      const auto pixels = screen.getBufferPtr() + row * 128;
      assert(!pixels[0] && !pixels[95]);
      assert(!memcmp(pixels, pixels + 32, 32));
      assert(!memcmp(pixels, pixels + 64, 32));
    }
    assert(screen.getBufferPtr()[128 * 4 + 1 + shift]);
  }
  checkPreview(argc > 1 ? argv[1] : nullptr);
  for (unsigned layout : {int(DisplaySimple), DisplayLeft | DisplayRight}) {
    for (unsigned row : {0, DisplayDistanceDetail | DisplayNumConfirmed,
                         int(DisplayNumConfirmed), DisplaySatellites | DisplayVelocity}) {
      checkUpdates(layout | row);
    }
  }

  for (unsigned i = 1; i <= 7; ++i) checkUpdates(528 | (i << 10) | (i << 13) | (i << 16));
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
  assert(bytes == 424 && transactions == 24);
  ++d.rawLeft;
  drawMeasurement(screen, dirty, d, &old);
  send();
  assert(bytes == 536 && transactions == 32);
  old = d;
  d.battery = 82;
  drawMeasurement(screen, dirty, d, &old);
  send();
  assert(bytes == 0);
  old = d;
  d.marker = Marker::Confirmed;
  drawMeasurement(screen, dirty, d, &old);
  assert(!dirty.empty());
  dirty.forEachSpan([](unsigned x, unsigned y, unsigned w) {
    assert(x == 12 && w == 4 && (y == 2 || y == 3));
  });
  dirty.clear();
  old = d;
  ++d.rawRight;
  drawMeasurement(screen, dirty, d, &old);
  assert(!dirty.empty());
  dirty.forEachSpan([](unsigned x, unsigned y, unsigned w) {
    assert(x == 10 && w == 6 && y >= 6);
  });
}
