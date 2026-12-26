// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include "displayMeasurement.h"

namespace display {
// Application state, sampled on the regular display tick. The sensor loop
// continues accepting new candidates throughout confirmation feedback.
class Ride {
 public:
  // hAcc is the horizontal error estimate in millimetres. Retain the
  // current level for an extra 0.5 m when accuracy deteriorates.
  Reception reception(bool receiver, bool fix, uint32_t mm) {
    if (!receiver) return quality = Reception::Missing;
    if (!fix) return quality = hadFix ? Reception::Lost : Reception::Searching;
    hadFix = true;
    if (!mm || mm == UINT32_MAX) return quality = Reception::Basic;
    if (mm <= (quality == Reception::Excellent ? 3000u : 2500u))
      return quality = Reception::Excellent;
    if (mm <= (quality >= Reception::Good ? 5500u : 5000u))
      return quality = Reception::Good;
    return quality = Reception::Basic;
  }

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
    // A warning stays visible. Show the bar again on recovery and on
    // connection changes. The live fields remain in place.
    const bool healthy = d.recording && !d.warning && !d.insidePrivacyArea &&
                         d.sd == Storage::Ready && d.gps >= Reception::Basic &&
                         d.battery > 10 && !d.stopped;
    // Normal hAcc fluctuations between three and four bars stay quiet.
    const auto reception = d.gps == Reception::Excellent ? Reception::Good : d.gps;
    const int level = batteryLevel(d.battery);
    if (!healthy || !wasHealthy || d.ble != lastBle || reception != lastGps || level != lastLevel)
      statusSince = now;
    wasHealthy = healthy;
    lastBle = d.ble;
    lastGps = reception;
    lastLevel = level;
    d.statusHidden = (d.options & HideStatus) && mode(d.options) != Mode::Minimal &&
                     healthy && now - statusSince >= 10000;
    d.minutes = (now - start) / 60000;
    d.shift = (d.options & PixelShift) && (d.minutes & 1);
    if (feedback && now - confirmedAt >= 1000) feedback = false;
    d.distance = feedback ? confirmedValue : candidate;
    d.marker = feedback ? Marker::Confirmed :
               candidate < MAX_SENSOR_VALUE ? Marker::Minimum : Marker::None;
  }

 private:
  bool hadFix = false;
  Reception quality = Reception::Missing;
  uint32_t statusSince = 0;
  bool wasHealthy = false;
  int lastLevel = -1;
  Bluetooth lastBle = Bluetooth::Off;
  Reception lastGps = Reception::Missing;
  bool started = false, feedback = false;
  uint32_t start = 0, lastMotion = 0, confirmedAt = 0;
  uint16_t confirmedValue = MAX_SENSOR_VALUE;
};
}
