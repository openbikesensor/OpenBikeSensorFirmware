// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "displayOptions.h"
#include "displayTiles.h"
#include "variant.h"

class U8G2;

namespace display {

// The application selects the confirmation candidate and rounds visible values.
struct MeasurementData {
  unsigned options;
  uint16_t distance, right, rawLeft, rawRight;
  int rate, pressed, confirmed, speed, satellites, battery, temperature;
  bool insidePrivacyArea;
#ifdef NERD_GPS
  int hdop, noise;
#elif defined(NERD_VOLT)
  int centivolts;
#elif defined(NERD_HEAP)
  unsigned freeKiB;
#endif
};

// A null previous snapshot denotes a freshly cleared layout.
void drawMeasurement(U8G2 &screen, DirtyTiles &dirty, const MeasurementData &data,
                     const MeasurementData *previous);

} // namespace display
