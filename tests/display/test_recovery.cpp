// g++ -std=c++17 -Isrc tests/display/test_recovery.cpp -o /tmp/test_recovery && /tmp/test_recovery
#include "displayRecovery.h"
#include <cassert>

int main() {
  display::Recovery recovery;
  assert(recovery.due(0) && !recovery.pending() && !recovery.needsInit());

  // Cross millis() rollover and keep failing past the range of a byte.
  uint32_t now = UINT32_MAX - 500;
  for (int attempt = 1; attempt <= 300; ++attempt) {
    recovery.failed(now);
    assert(recovery.pending());
    assert(recovery.needsInit() == (attempt >= 3));
    const uint32_t delay = attempt >= 4 ? 8000 : 1000u << (attempt - 1);
    assert(!recovery.due(now));
    assert(!recovery.due(now + delay - 1));
    assert(recovery.due(now + delay));
    // A late retry starts the next delay at the actual failure time.
    now += delay + 17000;
    assert(recovery.due(now));
  }

  recovery.synced();
  assert(recovery.due(now) && !recovery.pending() && !recovery.needsInit());
  recovery.failed(now);
  assert(!recovery.needsInit());
  assert(!recovery.due(now + 999));
  assert(recovery.due(now + 1000));
}
