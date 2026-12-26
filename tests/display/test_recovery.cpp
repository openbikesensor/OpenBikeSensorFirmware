// g++ -std=c++17 -Isrc tests/display/test_recovery.cpp -o /tmp/test_recovery && /tmp/test_recovery
#include "displayRecovery.h"
#include <cassert>

int main() {
  display::Recovery recovery;
  assert(recovery.due(0) && !recovery.pending() && !recovery.needsInit());

  const auto &stats = recovery.stats();
  assert(!stats.fullUs && !stats.maxUs && !stats.failures && !stats.recoveries);
  recovery.synced(42, 35000, true);
  recovery.synced(50, 900, false);
  assert(stats.fullUs == 35000 && stats.fullAt == 42 && stats.maxUs == 35000);
  assert(!stats.recoveries);

  // Cross millis() rollover and keep failing past the range of a byte.
  uint32_t now = UINT32_MAX - 500;
  for (int attempt = 1; attempt <= 300; ++attempt) {
    recovery.failed(now, 263);
    assert(recovery.pending());
    assert(stats.failures == unsigned(attempt) && stats.lastError == 263);
    assert(recovery.errorAge(now + 1000) == 1000);
    assert(recovery.needsInit() == (attempt >= 3));
    const uint32_t delay = attempt >= 4 ? 8000 : 1000u << (attempt - 1);
    assert(!recovery.due(now));
    assert(!recovery.due(now + delay - 1));
    assert(recovery.due(now + delay));
    // A late retry starts the next delay at the actual failure time.
    now += delay + 17000;
    assert(recovery.due(now));
  }

  assert(stats.fullAt == 42 && !stats.recoveries);
  recovery.synced(now, 34000, true);
  assert(stats.fullAt == now && stats.fullUs == 34000 && stats.maxUs == 35000);
  assert(stats.recoveries == 1 && stats.failures == 300 && stats.lastError == 263);
  recovery.synced(now + 1, 36000, true);
  assert(stats.maxUs == 36000 && stats.recoveries == 1);
  assert(recovery.due(now) && !recovery.pending() && !recovery.needsInit());
  recovery.failed(now, 263);
  assert(!recovery.needsInit());
  assert(!recovery.due(now + 999));
  assert(recovery.due(now + 1000));
}
