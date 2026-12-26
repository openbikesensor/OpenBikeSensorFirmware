// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <U8g2lib.h>
#include "displayMeasurement.h"

namespace display {

inline MeasurementData previewData(unsigned options) {
  MeasurementData d{};
  d.options = options;
  d.distance = 128;
  d.right = 91;
  d.rawLeft = 157;
  d.rawRight = 122;
  d.rate = 19;
  d.speed = 21;
  d.satellites = 12;
  d.pressed = 17;
  d.confirmed = 4;
  d.battery = 82;
  d.temperature = INT16_MIN;
#ifdef NERD_GPS
  d.hdop = 95;
  d.noise = 83;
#elif defined(NERD_VOLT)
  d.centivolts = 397;
#elif defined(NERD_HEAP)
  d.freeKiB = 92;
#endif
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
