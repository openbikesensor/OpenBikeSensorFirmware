#include "gpsrecoverystate.h"
#include "nvsstore.h"

namespace {
constexpr char GPS_RECOVERY_NAMESPACE[] = "obsgps";
constexpr char GPS_RECOVERY_NOFIX_KEY[] = "nofix_s";
constexpr char GPS_RECOVERY_STAGE_KEY[] = "stage";
}

bool GpsRecoveryState::load(uint32_t &noFixS, uint8_t &stage) {
  NvsStore store(GPS_RECOVERY_NAMESPACE);
  noFixS = store.getU32(GPS_RECOVERY_NOFIX_KEY, 0);
  stage = store.getU8(GPS_RECOVERY_STAGE_KEY, 0);
  return store.isOpen();
}

bool GpsRecoveryState::save(uint32_t noFixS, uint8_t stage) {
  NvsStore store(GPS_RECOVERY_NAMESPACE, false);
  return store.setU8(GPS_RECOVERY_STAGE_KEY, stage)
         && store.setU32(GPS_RECOVERY_NOFIX_KEY, noFixS)
         && store.commit();
}

bool GpsRecoveryState::clear() {
  NvsStore store(GPS_RECOVERY_NAMESPACE, false);
  return store.eraseAll() && store.commit();
}
