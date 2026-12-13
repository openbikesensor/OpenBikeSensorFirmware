#ifndef OBS_GPSRECOVERYSTATE_H
#define OBS_GPSRECOVERYSTATE_H

#include <Arduino.h>

/* Persists the GPS no-fix recovery progress (accumulated seconds without a
 * fix and the recovery stage reached) in NVS, so it survives power cycles. */
class GpsRecoveryState {
  public:
    static bool load(uint32_t &noFixS, uint8_t &stage);
    static bool save(uint32_t noFixS, uint8_t stage);
    static bool clear();
};

#endif
