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

inline int batteryLevel(int percent) {
  if (percent < 0) return -1;
  if (percent <= 5) return 0;
  if (percent <= 10) return 1;
  if (percent <= 30) return 2;
  if (percent <= 55) return 3;
  if (percent <= 80) return 4;
  return 5;
}

const uint8_t *batteryIcon(int percent);

struct MeasurementData {
  unsigned options;
  uint16_t distance, rawLeft, rawRight;
  int rate, confirmed, speed, satellites, battery, centivolts;
  int hdop = -1, accuracyDm = -1; // Hundredths of HDOP and decimetres of hAcc.
  int temperature = INT16_MIN;
  Marker marker;
  Reception gps;
  Bluetooth ble;
  Storage sd;
  bool insidePrivacyArea, recording, warning;
  bool stopped, night, shift;
  bool statusHidden = false;
  unsigned minutes;
};

void drawMeasurement(U8G2 &screen, DirtyTiles &dirty, const MeasurementData &data,
                     const MeasurementData *previous);
} // namespace display
