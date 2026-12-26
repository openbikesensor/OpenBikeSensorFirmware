// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cmath>
#include <ctime>

namespace display {

// NOAA General Solar Position Calculations, using UTC and east-positive longitude.
// https://gml.noaa.gov/grad/solcalc/solareqns.PDF
inline bool sunBelowHorizon(const tm &utc, double latitude, double longitude) {
  constexpr double rad = 3.141592653589793 / 180;
  const int year = utc.tm_year + 1900;
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  const int minutes = utc.tm_hour * 60 + utc.tm_min;
  const double g = 360 * rad * (utc.tm_yday + minutes / 1440.0 - 0.5) / (leap ? 366 : 365);
  const double equation = 229.18 * (0.000075 + 0.001868 * cos(g) - 0.032077 * sin(g)
                                   - 0.014615 * cos(2*g) - 0.040849 * sin(2*g));
  const double decl = 0.006918 - 0.399912 * cos(g) + 0.070257 * sin(g)
                      - 0.006758 * cos(2*g) + 0.000907 * sin(2*g)
                      - 0.002697 * cos(3*g) + 0.00148 * sin(3*g);
  const double angle = rad * (minutes / 4.0 + equation / 4 + longitude - 180);
  const double lat = rad * latitude;
  // Compare directly, including polar day/night where sunrise may not exist.
  return sin(lat) * sin(decl) + cos(lat) * cos(decl) * cos(angle) < cos(90.833 * rad);
}

class NightMode {
 public:
  bool update(time_t utc, bool fix, double lat, double lon) {
    if (fix && std::abs(lat) <= 90 && std::abs(lon) <= 180) {
      latitude = lat;
      longitude = lon;
      if (!located) minute = -1;
      located = true;
    }
    if (minute != utc / 60) {
      tm now{};
      if (!gmtime_r(&utc, &now)) return false;
      minute = utc / 60;
      night = located ? sunBelowHorizon(now, latitude, longitude)
                      : now.tm_hour < 6 || now.tm_hour >= 19;
    }
    return night;
  }

 private:
  // Keep the last fix in RAM only so reception gaps do not switch brightness.
  double latitude = 0, longitude = 0;
  time_t minute = -1;
  bool located = false, night = false;
};
}
