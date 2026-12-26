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
