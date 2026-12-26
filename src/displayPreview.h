// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <U8g2lib.h>
#include "displayMeasurement.h"

namespace display {

inline MeasurementData previewData(unsigned options, bool stopped = false) {
  MeasurementData d{};
  d.options = options;
  // Show the steady state after ten seconds of trouble-free riding.
  d.stopped = stopped;
  d.minutes = 83;
  d.statusHidden = !stopped && (options & HideStatus);
  d.distance = 128;
  d.rawLeft = 157;
  d.rawRight = 122;
  d.rate = 19;
  d.speed = 21;
  d.hdop = 95;
  d.accuracyDm = 24;
  d.satellites = 12;
  d.confirmed = 4;
  d.battery = 82;
  d.marker = Marker::Minimum;
  d.gps = Reception::Excellent;
  d.sd = Storage::Ready;
  d.recording = true;
  d.ble = Bluetooth::Connected;
  d.centivolts = 397;
  return d;
}

// The one-page driver has its own 128-byte scratch area. The authenticated
// server lock serializes previews. Never send pages to the physical display.
template<typename Writer>
bool writePreview(const MeasurementData &data, Writer write) {
  U8G2 preview;
  u8g2_Setup_ssd1306_i2c_128x64_noname_1(preview.getU8g2(), U8G2_R0,
                                        u8x8_byte_empty, u8x8_dummy_cb);
  preview.setFontPosTop();
  preview.setFontMode(1);
  DirtyTiles ignored;
  for (int row = 0; row < 8; ++row) {
    preview.setBufferCurrTileRow(row);
    preview.clearBuffer();
    drawMeasurement(preview, ignored, data, nullptr);
    if (!write(preview.getBufferPtr(), 128)) return false;
  }
  return true;
}

} // namespace display
