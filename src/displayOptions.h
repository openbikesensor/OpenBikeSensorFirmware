// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

enum DisplayOptions {
  DisplaySatellites = 0x01,  // 1
  DisplayVelocity = 0x02,   // 2
  DisplayLeft = 0x04,       // 4
  DisplayRight = 0x08,      // 8
  DisplaySimple = 0x10,     // 16
  DisplaySwapSensors = 0x20, // 32
  DisplayInvert = 0x40,     // 64
  DisplayFlip = 0x80,       // 128
  DisplayNumConfirmed = 0x100, //256
  DisplayDistanceDetail = 0x200 // 512
};

// Keep the low ten bits readable by older firmware. Zero in a field means
// the original left/rate/right assignment for that position.
namespace display {
constexpr unsigned LayoutMask = DisplaySatellites | DisplayVelocity | DisplayLeft | DisplayRight |
                                DisplaySimple | DisplayNumConfirmed | DisplayDistanceDetail;
enum class Mode { Minimal, Standard, Nerd };
constexpr Mode mode(unsigned bits) {
  if (bits & DisplayDistanceDetail) return Mode::Nerd;
  return bits & DisplaySimple ? Mode::Minimal : Mode::Standard;
}
enum class Field { Default, Left, Rate, Right, Satellites, Speed, Voltage, Confirmations, Hdop, HAcc };
constexpr Field field(unsigned bits, unsigned index) {
  // Extend each field by one high bit without moving the OLED controls.
  const unsigned code = ((bits >> (10 + 3 * index)) & 7) | (((bits >> (22 + index)) & 1) << 3);
  if (code > unsigned(Field::HAcc)) return Field(index + 1);
  return Field(code ? code : index + 1);
}
constexpr unsigned AutoContrast = 1u << 19;
constexpr unsigned DimStopped = 1u << 20;
constexpr unsigned PixelShift = 1u << 21;
constexpr unsigned HideStatus = 1u << 25;
constexpr unsigned OptionsMask = (1u << 26) - 1;
}
