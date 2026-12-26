// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayMeasurement.h"
#include "fonts/OBS-Icons.h"
#include <U8g2lib.h>
#include <stdio.h>
#include <algorithm>
#include <array>

namespace display {
const uint8_t *batteryIcon(int percent) {
  using namespace ObsIcons;
  static constexpr std::array<const uint8_t *, 6> levels{
      batteryLow, battery0, battery1, battery2, battery3, battery4};
  return percent < 0 ? nullptr : levels[batteryLevel(percent)];
}

namespace {
using Icon = const uint8_t *;

Icon status(const MeasurementData &d, int slot) {
  using namespace ObsIcons;
  static const Icon reception[] = {gpsError, gpsSatellite, gpsNoFix, gps2, gps3, gps4};
  switch (slot) {
    case 0: return reception[int(d.gps)];
    case 1:
      if (d.sd == Storage::Ready) return sd;
      return d.sd == Storage::Missing ? sdMissing : sdError;
    case 2: return d.recording ? record : recordOff;
    case 3: return d.insidePrivacyArea ? privacy : nullptr;
    case 4:
      if (d.ble == Bluetooth::Connected) return bleConnected;
      return d.ble == Bluetooth::Advertising ? bleAdv : nullptr;
    case 5: return nullptr; // Wi-Fi is powered off during measurement.
    case 6: return d.warning ? warn : nullptr;
    default: return batteryIcon(d.battery);
  }
}

int liveValue(const MeasurementData &d, Field f) {
  switch (f) {
    case Field::Left: return d.rawLeft && d.rawLeft < MAX_SENSOR_VALUE ? d.rawLeft : -1;
    case Field::Right: return d.rawRight && d.rawRight < MAX_SENSOR_VALUE ? d.rawRight : -1;
    case Field::Rate: return d.rate;
    case Field::Satellites: return d.satellites;
    case Field::Speed: return d.speed;
    case Field::Voltage: return d.centivolts;
    case Field::Hdop: return d.hdop;
    case Field::HAcc: return d.accuracyDm;
    case Field::Confirmations: return d.confirmed;
    default: return -1;
  }
}

using Label = std::array<char, 32>;

int formatLiveValue(Label &buf, Field field, int v) {
  if (v < 0) return snprintf(buf.data(), buf.size(), "--");
  const char *suffix = "";
  switch (field) {
    case Field::Hdop: return snprintf(buf.data(), buf.size(), "D%d.%02d", v / 100, v % 100);
    case Field::HAcc:
      if (v < 1000) return snprintf(buf.data(), buf.size(), "%d.%dm", v / 10, v % 10);
      if (v < 99995) return snprintf(buf.data(), buf.size(), "%dm", (v + 5) / 10);
      return snprintf(buf.data(), buf.size(), ">9km");
    case Field::Voltage: return snprintf(buf.data(), buf.size(), "%d.%02dV", v / 100, v % 100);
    case Field::Rate: suffix = "Hz"; break;
    case Field::Speed: suffix = "km/h"; break;
    case Field::Satellites: suffix = "sat"; break;
    case Field::Confirmations: suffix = "x"; break;
    default: break;
  }
  return snprintf(buf.data(), buf.size(), "%d%s", v, suffix);
}

struct MeasurementView {
  U8G2 &s;
  DirtyTiles &dirty;
  const MeasurementData &d;
  const MeasurementData &old;
  const bool first;
  const int dx;

  void clear(const Rect &r) {
    s.setClipWindow(r.x, r.y, r.x + r.width, r.y + r.height);
    s.setDrawColor(0);
    s.drawBox(r.x, r.y, r.width, r.height);
    s.setDrawColor(1);
    dirty.mark(r);
  }

  void text(const Rect &r, const char *str, Icon font = u8g2_font_7x13B_tr) {
    s.setFont(font);
    int width = s.getStrWidth(str);
    // Never wrap a negative origin into U8g2's unsigned coordinates or
    // show a clipped number that could be mistaken for a smaller value.
    if (width > r.width) {
      str = "--";
      s.setFont(u8g2_font_7x13B_tr);
      width = s.getStrWidth(str);
    }
    const int space = r.width - width;
    const int x = r.x + std::min(space / 2 + dx, space);
    const int y = r.y + (r.height - s.getAscent()) / 2 - 1;
    s.drawStr(x, y, str);
  }

  void statusBar(bool redraw) {
    for (int i = 0; i < 8; ++i) {
      Icon icon = status(d, i);
      if (!redraw && status(old, i) == icon) continue;
      clear({16 * i, 0, 16, 16});
      // Full-width bitmaps must stay inside their slots.
      const bool room = (i == 0 && icon != ObsIcons::gpsSatellite) || (i >= 1 && i <= 3);
      if (icon) s.drawXBMP(16 * i + (room ? dx : 0), 0, 16, 16, icon);
    }
  }

  void stationary() {
    Label buf;
    auto stat = [this](const Rect &r, const char *value) {
      s.setFont(u8g2_font_logisoso18_tr);
      text(r, value, s.getStrWidth(value) + 2 <= r.width ? u8g2_font_logisoso18_tr : u8g2_font_7x13B_tr);
    };
    if (first || d.minutes != old.minutes || d.temperature != old.temperature) {
      clear({0, 16, 128, 24});
      snprintf(buf.data(), buf.size(), "%uh %02umin", d.minutes / 60, d.minutes % 60);
      if (d.temperature != INT16_MIN) {
        stat({0, 16, 80, 24}, buf.data());
        snprintf(buf.data(), buf.size(), "%dC", d.temperature);
        stat({80, 16, 48, 24}, buf.data());
      } else stat({0, 16, 128, 24}, buf.data());
    }
    if (first || d.confirmed != old.confirmed) {
      clear({0, 40, 64, 24});
      s.drawXBMP(2 + dx, 44, 16, 16, ObsIcons::confirm);
      snprintf(buf.data(), buf.size(), "%d", d.confirmed);
      stat({18, 40, 46, 24}, buf.data());
    }
    if (first || d.battery != old.battery) {
      clear({64, 40, 64, 24});
      snprintf(buf.data(), buf.size(), "%d%%", d.battery);
      stat({64, 40, 64, 24}, d.battery >= 0 ? buf.data() : "--");
    }
  }

  void mainValue(bool showStatus, Mode layout, bool redrawMain) {
    // The live row owns the bottom 16 pixels even when the status bar changes.
    const int top = showStatus ? 16 : 0;
    const int height = (layout == Mode::Nerd ? 48 : 64) - top;
    if (redrawMain || d.distance != old.distance) {
      Rect area{0, top, 96, height};
      clear(area);
      Label buf;
      const int count = d.distance < MAX_SENSOR_VALUE
          ? snprintf(buf.data(), buf.size(), "%u", unsigned(d.distance))
          : snprintf(buf.data(), buf.size(), "---");
      const char *digits = buf.data();
      if (height == 64) {
        // The 29 px glyphs have a 37 px advance. Pack them into 32 px
        // columns, retaining the full 58 px height and three clear pixels.
        s.setFont(u8g2_font_logisoso58_tn);
        int x = (96 - 32 * count) / 2 - 3 + dx;
        // The first glyph can start at -3. U8g2 adds the left bearing
        // in unsigned coordinate space before drawing the visible pixels.
        for (; *digits; ++digits, x += 32) s.drawGlyph(static_cast<u8g2_uint_t>(x), 2, *digits);
      } else {
        text(area, digits, height == 48 ? u8g2_font_logisoso42_tn : u8g2_font_logisoso30_tn);
      }
    }
    if (redrawMain || d.marker != old.marker) {
      clear({96, top, 32, height / 2});
      if (d.marker == Marker::Minimum && height >= 48) {
        text({96, top, 32, height / 2}, "MIN");
      } else if (d.marker != Marker::None) {
        s.drawXBMP(104 + dx, top + height / 4 - 8, 16, 16,
                   d.marker == Marker::Confirmed ? ObsIcons::confirm : ObsIcons::min);
      }
    }
    if (redrawMain) {
      Rect unit{96, top + height / 2, 32, height / 2};
      clear(unit);
      text(unit, "cm");
    }
  }

  void liveRow() {
    Label buf;
    for (int i = 0; i < 3; ++i) {
      const auto f = field(d.options, i);
      const int v = liveValue(d, f);
      if (!first && v == liveValue(old, f)) continue;
      Rect r{43 * i, 48, 42, 16};
      clear(r);
      if (f == Field::Left || f == Field::Right) {
        const bool left = f == Field::Left;
        s.drawXBMP(r.x + (left ? 0 : 25) + dx, 48, 16, 16,
                   left ? ObsIcons::left : ObsIcons::right);
        if (left) r.x += 16;
        r.width -= 16;
      }
      const int length = formatLiveValue(buf, f, v);
      text(r, buf.data(), length > 5 ? u8g2_font_6x10_tr : u8g2_font_7x13B_tr);
    }
    if (first) {
      s.setMaxClipWindow();
      for (int x : {42, 85}) s.drawVLine(x, 50, 12);
    }
  }
};
} // namespace

void drawMeasurement(U8G2 &s, DirtyTiles &dirty, const MeasurementData &d,
                     const MeasurementData *previous) {
  const auto &old = previous ? *previous : d;
  const bool first = !previous || d.shift != old.shift || d.stopped != old.stopped ||
                     d.options != old.options;
  const Mode layout = mode(d.options);
  MeasurementView view{s, dirty, d, old, first, d.shift ? 1 : 0};
  if (first) view.clear({0, 0, 128, 64});
  const bool showStatus = d.stopped || (layout != Mode::Minimal && !d.statusHidden);
  const bool resized = !d.stopped && layout != Mode::Minimal && d.statusHidden != old.statusHidden;
  if (showStatus) view.statusBar(first || resized);
  if (d.stopped) {
    view.stationary();
  } else {
    view.mainValue(showStatus, layout, first || resized);
    if (layout == Mode::Nerd) view.liveRow();
  }
  s.setMaxClipWindow();
}
} // namespace display
