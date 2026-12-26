// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayPreview.h"
#include "displayRide.h"
#include "displayNight.h"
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
    d.hdop = i % 3 ? i * 18 : -1;
    d.accuracyDm = i % 4 ? i * 50 : -1;
    d.statusHidden = i % 7 == 0;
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
  for (unsigned n = 0; n < 1024 + 2000 + 2; ++n) {
    const bool stopped = n == 3025;
    unsigned bits = n < 1024 ? n : 528;
    if (n >= 1024) {
      unsigned codes = n - 1024;
      for (unsigned i = 0; i < 3; ++i, codes /= 10) {
        const unsigned code = codes % 10;
        bits |= (code & 7) << (10 + 3*i);
        bits |= (code >> 3) << (22 + i);
        assert(unsigned(field(bits, i)) == (code ? code : i + 1));
      }
    }
    if (n >= 2024) bits |= HideStatus;
    if (n == 3024) bits = 12 | HideStatus;
    if (bits & (DisplaySwapSensors | DisplayFlip | DisplayInvert)) continue;
    const auto data = previewData(bits, stopped);
    DirtyTiles dirty;
    screen.clearBuffer();
    drawMeasurement(screen, dirty, data, nullptr);
    if (bits & HideStatus) {
      // The first page contains either the enlarged number or the restored status.
      const auto top = screen.getBufferPtr();
      assert(std::any_of(top, top + 96, [](uint8_t b) { return b != 0; }));
    }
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
      const int length = stopped ? snprintf(path, sizeof(path), "%s/stand.bin", directory)
                                 : snprintf(path, sizeof(path), "%s/%u.bin", directory, bits);
      assert(length > 0 && length < int(sizeof(path)));
      auto file = fopen(path, "wb");
      assert(file && fwrite(expected.data(), 1, offset, file) == offset);
      assert(!fclose(file));
    }
  }
  int calls = 0;
  assert(!writePreview(previewData(16), [&](const uint8_t *, size_t) { return ++calls < 2; }));
  assert(calls == 2 && bytes == 0 && transactions == 0);
}

static void checkNight() {
  constexpr time_t summer = 1782069300; // 21 June 2026, 19:15 UTC
  constexpr time_t winter = 1797868800; // 21 December 2026, 16:00 UTC
  NightMode night;
  assert(night.update(summer, false, 0, 0));
  assert(!night.update(summer, true, 52.52, 13.41)); // Berlin before sunset
  assert(!night.update(summer + 60, false, 0, 0));
  assert(night.update(summer + 3600, true, 52.52, 13.41));
  assert(night.update(winter, true, 52.52, 13.41));
  assert(!night.update(winter + 60, true, 40.71, -74.01)); // New York
  assert(night.update(winter + 120, true, 80, 0));
  assert(!night.update(summer, true, 80, 0));
}

static void checkAccuracy() {
  Ride ride;
  assert(ride.reception(false, false, 0) == Reception::Missing);
  assert(ride.reception(true, false, 1000) == Reception::Searching);
  assert(ride.reception(true, true, 2500) == Reception::Excellent);
  assert(ride.reception(true, true, 3000) == Reception::Excellent);
  assert(ride.reception(true, true, 3001) == Reception::Good);
  assert(ride.reception(true, true, 2501) == Reception::Good);
  assert(ride.reception(true, true, 5500) == Reception::Good);
  assert(ride.reception(true, true, 5501) == Reception::Basic);
  assert(ride.reception(true, true, 5001) == Reception::Basic);
  assert(ride.reception(true, true, 5000) == Reception::Good);
  assert(ride.reception(true, true, 0) == Reception::Basic);
  assert(ride.reception(true, true, UINT32_MAX) == Reception::Basic);
  assert(ride.reception(true, false, 1000) == Reception::Lost);
  // A new fix must qualify on its own, without the previous fix's hysteresis.
  assert(ride.reception(true, true, 2000) == Reception::Excellent);
  assert(ride.reception(true, false, 2000) == Reception::Lost);
  assert(ride.reception(true, true, 2800) == Reception::Good);
}

static void checkBattery() {
  assert(batteryIcon(-1) == nullptr);
  assert(batteryLevel(-1) == -1);
  constexpr std::array<int, 6> thresholds{5, 10, 30, 55, 80, 100};
  int first = 0;
  int level = 0;
  for (int last : thresholds) {
    assert(batteryLevel(first) == level);
    assert(batteryLevel(last) == level);
    assert(batteryIcon(first) != batteryIcon(first - 1));
    assert(batteryIcon(first) == batteryIcon(last));
    first = last + 1;
    ++level;
  }
}

static void checkLiveWidth() {
  // The leftmost slot has no space for a negative text origin.
  auto d = previewData(DisplayDistanceDetail | (unsigned(Field::Speed) << 10));
  DirtyTiles dirty;
  for (bool shift : {false, true}) {
    d.shift = shift;
    d.speed = -1;
    drawMeasurement(screen, dirty, d, nullptr);
    std::array<uint8_t, 1024> missing;
    memcpy(missing.data(), screen.getBufferPtr(), missing.size());
    auto old = d;
    d.speed = 123; // "123km/h" still fits in 42 pixels.
    drawMeasurement(screen, dirty, d, &old);
    assert(memcmp(missing.data(), screen.getBufferPtr(), missing.size()));
    old = d;
    d.speed = 1234;
    drawMeasurement(screen, dirty, d, &old);
    assert(!memcmp(missing.data(), screen.getBufferPtr(), missing.size()));
  }
}

static void checkResize() {
  DirtyTiles dirty;
  std::array<uint8_t, 1024> original, minimal;
  drawMeasurement(screen, dirty, previewData(16), nullptr);
  memcpy(minimal.data(), screen.getBufferPtr(), minimal.size());
  for (unsigned bits : {12u, 528u}) {
    auto normal = previewData(bits);
    auto hidden = normal;
    hidden.statusHidden = true;
    drawMeasurement(screen, dirty, normal, nullptr);
    memcpy(original.data(), screen.getBufferPtr(), original.size());
    dirty.clear();
    drawMeasurement(screen, dirty, hidden, &normal);
    if (bits == 12) {
      assert(!memcmp(minimal.data(), screen.getBufferPtr(), minimal.size()));
    } else {
      dirty.forEachSpan([](unsigned, unsigned y, unsigned) { assert(y < 6); });
      assert(!memcmp(original.data() + 768, screen.getBufferPtr() + 768, 256));
      std::array<uint8_t, 768> enlarged;
      memcpy(enlarged.data(), screen.getBufferPtr(), enlarged.size());
      drawMeasurement(screen, dirty, previewData(12), nullptr);
      assert(!memcmp(enlarged.data(), screen.getBufferPtr() + 256, enlarged.size()));
      drawMeasurement(screen, dirty, hidden, nullptr);
    }
    drawMeasurement(screen, dirty, normal, &hidden);
    assert(!memcmp(original.data(), screen.getBufferPtr(), original.size()));
  }
}

static void checkStatus() {
  Ride ride;
  auto d = previewData(528 | HideStatus);
  constexpr uint32_t start = UINT32_MAX - 1000;
  auto visible = [&](unsigned elapsed) {
    ride.update(d, start + elapsed, 120);
    return !d.statusHidden;
  };
  assert(visible(0));
  d.gps = Reception::Good;
  assert(visible(9999) && !visible(10000));
  d.gps = Reception::Excellent;
  assert(!visible(11000));
  d.gps = Reception::Basic;
  assert(visible(12000) && !visible(22000));
  d.ble = Bluetooth::Advertising;
  assert(visible(23000) && !visible(33000));
  d.battery = 79;
  assert(visible(34000) && !visible(44000));
  d.insidePrivacyArea = true;
  assert(visible(45000) && visible(56000));
  d.insidePrivacyArea = false;
  assert(visible(57000) && !visible(67000));
  d.warning = true;
  assert(visible(68000) && visible(79000));
  d.warning = false;
  d.gps = Reception::Lost;
  assert(visible(80000) && visible(91000));
  d.options = 12;
  d.gps = Reception::Good;
  assert(visible(92000) && visible(103000));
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
  checkNight();
  checkAccuracy();
  checkBattery();
  checkStatus();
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
  checkLiveWidth();
  checkResize();
  checkPreview(argc > 1 ? argv[1] : nullptr);
  for (unsigned layout : {int(DisplaySimple), DisplayLeft | DisplayRight}) {
    for (unsigned row : {0, DisplayDistanceDetail | DisplayNumConfirmed,
                         int(DisplayNumConfirmed), DisplaySatellites | DisplayVelocity}) {
      checkUpdates(layout | row);
    }
  }

  for (unsigned i = 1; i <= 7; ++i) checkUpdates(528 | (i << 10) | (i << 13) | (i << 16));
  checkUpdates(528 | (7 << 22) | (1 << 13));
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
