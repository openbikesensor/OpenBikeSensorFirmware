// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayMeasurement.h"
#include "fonts/fonts.h"
#include "fonts/logos.h"
#include <stdio.h>

namespace display {
namespace {
int batteryIcon(int percent) {
  if (percent < 0) return -1;
  return (percent > 10) + (percent > 30) + (percent > 50)
       + (percent > 70) + (percent > 90);
}
}

void drawMeasurement(U8G2 &screen, DirtyTiles &dirty, const MeasurementData &d,
                     const MeasurementData *previous) {
  const bool first = previous == nullptr;
  const auto &old = first ? d : *previous;
  const bool simple = d.options & DisplaySimple;

  // Preserve the legacy text origins. Each field owns its clearing and clipping area.
  auto text = [&](Rect r, int x, int y, const uint8_t *font, const char *value) {
    screen.setClipWindow(r.x, r.y, r.x + r.width, r.y + r.height);
    screen.setDrawColor(0);
    screen.drawBox(r.x, r.y, r.width, r.height);
    screen.setDrawColor(1);
    screen.setFont(font);
    screen.drawStr(x, y, value);
    screen.setMaxClipWindow();
    dirty.mark(r);
  };
  auto icon = [&](int x, const uint8_t *bitmap) {
    screen.setDrawColor(0);
    screen.drawBox(x, 2, 8, 9);
    screen.setDrawColor(1);
    if (bitmap) screen.drawXBM(x, 2, 8, 9, bitmap);
    dirty.mark({x, 2, 8, 9});
  };
  char buf[48];
  auto distance = [&](int value, bool right) {
    const bool valid = value != MAX_SENSOR_VALUE;
    if (valid) snprintf(buf, sizeof(buf), "%03d", value);
    if (simple) {
      text({0, 0, 80, 40}, 1, 1, OpenSans_Regular_33, valid ? buf : "");
    } else {
      text({right ? 64 : 0, 11, 64, 29}, right ? 73 : 8, 11,
           OpenSans_Regular_24, valid ? buf : "---");
    }
  };
  if (simple && first) text({88, 16, 40, 24}, 91, 16, OpenSans_Regular_14, "cm");
  if (simple || (d.options & DisplayLeft)) {
    if (!simple && (first || old.insidePrivacyArea != d.insidePrivacyArea)) {
      text({0, 0, 30, 11}, d.insidePrivacyArea ? 6 : 8, 1, OpenSans_Regular_7, d.insidePrivacyArea ? "(Left)" : "Left");
    }
    if (first || d.distance != old.distance) distance(d.distance, false);
  }
  if (!simple && (d.options & DisplayRight)) {
    if (first) text({96, 0, 32, 11}, 98, 1, OpenSans_Regular_7, "Right");
    if (first || d.right != old.right) distance(d.right, true);
  }

  if (d.options & DisplayDistanceDetail) {
#ifdef NERD_GPS
    if (first || d.satellites != old.satellites || d.hdop != old.hdop || d.noise != old.noise) {
      char hdop[16]{};
      if (d.hdop) snprintf(hdop, sizeof(hdop), "%d.%02d", d.hdop / 100, d.hdop % 100);
      snprintf(buf, sizeof(buf), "%02ds|%s|%03d", d.satellites, hdop, d.noise);
#elif defined(NERD_VOLT)
    if (first || d.rawLeft != old.rawLeft || d.rate != old.rate || d.centivolts != old.centivolts) {
      snprintf(buf, sizeof(buf), "%03d|%02d|%d.%02dV", d.rawLeft, d.rate, d.centivolts / 100, d.centivolts % 100);
#elif defined(NERD_HEAP)
    if (first || d.rawLeft != old.rawLeft || d.rate != old.rate || d.freeKiB != old.freeKiB) {
      snprintf(buf, sizeof(buf), "%03d|%02d|%uk", d.rawLeft, d.rate, d.freeKiB);
#else
    if (first || d.rawLeft != old.rawLeft || d.rate != old.rate || d.rawRight != old.rawRight) {
      snprintf(buf, sizeof(buf), "%03d|%02d|%03d", d.rawLeft, d.rate, d.rawRight);
#endif
      text({8, 40, 120, 24}, 8, 41, OpenSans_Regular_14, buf);
    }
  } else {
    auto number = [&](bool right, int value, int before, const char *label) {
      const int x = right ? 68 : 8;
      if (first || value != before) {
        if (value >= 0) snprintf(buf, sizeof(buf), "%02d", value);
        // Keep three-digit counts clear of the adjacent label.
        text({x - 4, 40, 34, 24}, value >= 100 ? x - 4 : x, 41,
             value >= 1000 ? OpenSans_Regular_7 : OpenSans_Regular_14, value >= 0 ? buf : "--");
      }
      if (first) text({x + 30, 48, 26, 16}, x + 30, 51, OpenSans_Regular_7, label);
    };
    if (d.options & DisplayNumConfirmed) {
      number(false, d.pressed, old.pressed, "press");
      number(true, d.confirmed, old.confirmed, "conf");
    } else {
      if (d.options & DisplayVelocity) number(false, d.speed, old.speed, "km/h");
      if (d.options & DisplaySatellites) number(true, d.satellites, old.satellites, "sats");
    }
  }

  const int level = batteryIcon(d.battery);
  if (first || level != batteryIcon(old.battery)) {
    static const uint8_t *const images[] = {BatterieLogo6, BatterieLogo5, BatterieLogo4,
                                            BatterieLogo3, BatterieLogo2, BatterieLogo1};
    icon(simple ? 97 : 65, level < 0 ? nullptr : images[level]);
  }
  if (first || d.battery != old.battery) {
    const int x = simple ? 105 : 73;
    if (level >= 0) snprintf(buf, sizeof(buf), "%d%%", d.battery);
    text({x, 0, 23, 8}, x + 1, 1, OpenSans_Regular_6, level < 0 ? "" : buf);
  }
  if (!simple && (first || d.temperature != old.temperature)) {
    const bool valid = d.temperature != INT16_MIN;
    if (first || valid != (old.temperature != INT16_MIN)) icon(30, valid ? TempLogo : nullptr);
    if (valid) snprintf(buf, sizeof(buf), "%d°C", d.temperature);
    text({38, 0, 27, 11}, 38, 1, OpenSans_Regular_6, valid ? buf : "");
  }
}
} // namespace display
