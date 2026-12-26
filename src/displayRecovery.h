// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <stdint.h>

namespace display {

class Recovery {
 public:
  bool pending() const { return failures != 0; }
  bool needsInit() const { return failures >= 3; }

  bool due(uint32_t now) const {
    return now - failedAt >= delayMs[failures];
  }

  // Record once per failed attempt, after the last bus operation.
  void failed(uint32_t now) {
    failedAt = now;
    if (failures < 4) ++failures;
  }

  // Only a successful frame transfer completes recovery.
  void synced() { failures = 0; }

 private:
  static constexpr uint16_t delayMs[] = {0, 1000, 2000, 4000, 8000};
  uint32_t failedAt = 0;
  uint8_t failures = 0;
};

} // namespace display
