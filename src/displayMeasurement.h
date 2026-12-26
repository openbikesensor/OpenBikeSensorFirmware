// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "displayOptions.h"
#include "displayTiles.h"
#include "variant.h"

class U8G2;

namespace display {
enum class Marker { None, Minimum, Confirmed };
enum class Reception { Missing, Searching, Lost, Basic, Good, Excellent };
enum class Bluetooth { Off, Advertising, Connected };
enum class Storage { Missing, Ready, Error };

struct MeasurementData {
  unsigned options;
  uint16_t distance, rawLeft, rawRight;
  int rate, confirmed, speed, satellites, battery, centivolts;
  int temperature = INT16_MIN;
  Marker marker;
  Reception gps;
  Bluetooth ble;
  Storage sd;
  bool insidePrivacyArea, recording, warning;
  bool stopped, night, shift;
  unsigned minutes;
};

void drawMeasurement(U8G2 &screen, DirtyTiles &dirty, const MeasurementData &data,
                     const MeasurementData *previous);
} // namespace display
