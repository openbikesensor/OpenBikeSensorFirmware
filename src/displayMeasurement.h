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
  return percent < 0 ? -1 : percent <= 5 ? 0 : percent <= 10 ? 1 :
         percent <= 30 ? 2 : percent <= 55 ? 3 : percent <= 80 ? 4 : 5;
}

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
