// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include "displayMeasurement.h"

namespace display {
// Application state, sampled on the regular display tick. The sensor loop
// continues accepting new candidates throughout confirmation feedback.
class Ride {
 public:
  void confirm(uint32_t now, uint16_t value) {
    feedback = true;
    confirmedAt = now;
    confirmedValue = value;
    lastMotion = now;
  }

  void update(MeasurementData &d, uint32_t now, uint16_t candidate) {
    if (!started) {
      started = true;
      start = lastMotion = now;
    }
    if (d.speed != 0) lastMotion = now; // Includes missing or stale fixes.
    d.stopped = now - lastMotion >= 30000;
    d.minutes = (now - start) / 60000;
    d.shift = (d.options & PixelShift) && (d.minutes & 1);
    if (feedback && now - confirmedAt >= 1000) feedback = false;
    d.distance = feedback ? confirmedValue : candidate;
    d.marker = feedback ? Marker::Confirmed :
               candidate < MAX_SENSOR_VALUE ? Marker::Minimum : Marker::None;
  }

 private:
  bool started = false, feedback = false;
  uint32_t start = 0, lastMotion = 0, confirmedAt = 0;
  uint16_t confirmedValue = MAX_SENSOR_VALUE;
};
}
