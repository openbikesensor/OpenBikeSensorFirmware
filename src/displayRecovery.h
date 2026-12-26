// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <stdint.h>

namespace display {

struct TransferStats {
  uint32_t fullUs = 0, fullAt = 0, maxUs = 0;
  uint32_t failures = 0, recoveries = 0;
  int lastError = 0;
};

class Recovery {
 public:
  const TransferStats &stats() const { return history; }
  uint32_t errorAge(uint32_t now) const { return now - failedAt; }
  bool pending() const { return failures != 0; }
  bool needsInit() const { return failures >= 3; }

  bool due(uint32_t now) const {
    return now - failedAt >= delayMs[failures];
  }

  // Record once per failed attempt, after the last bus operation.
  void failed(uint32_t now, int error) {
    ++history.failures;
    history.lastError = error;
    failedAt = now;
    if (failures < 4) ++failures;
  }

  // Only a successful frame transfer completes recovery.
  void synced(uint32_t now, uint32_t durationUs, bool full) {
    if (durationUs > history.maxUs) history.maxUs = durationUs;
    if (full) {
      history.fullAt = now;
      history.fullUs = durationUs;
    }
    if (pending()) ++history.recoveries;
    failures = 0;
  }

 private:
  static constexpr uint16_t delayMs[] = {0, 1000, 2000, 4000, 8000};
  TransferStats history;
  uint32_t failedAt = 0;
  uint8_t failures = 0;
};

} // namespace display
