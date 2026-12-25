#include "variant.h"

#include <Arduino.h>
#include "pgaSensor.h"

namespace {
ObsVariant hardware = ObsVariant::Classic;
constexpr uint8_t HARDWARE_ID_PIN = 35;
}

PgaPins pgaPins(uint8_t channel, ObsVariant variant) {
  if (channel == 0) {
    return {25, 33, 32};
  }
  return {14, 15, uint8_t(variant == ObsVariant::Pro21 ? 21 : 26)};
}

ObsVariant detectObsVariant() {
  // Probe before initializing I2C: GPIO21 is OLED SDA on Classic and newer Pro boards.
  // Read the shared channel first, then confirm the wiring with the second PGA.
  const bool firstPga = PGASensorManager::probe(pgaPins(0, ObsVariant::Pro21));
  const bool newerWiring = PGASensorManager::probe(pgaPins(1, ObsVariant::Pro22Or23));
  const bool olderWiring = !newerWiring && PGASensorManager::probe(pgaPins(1, ObsVariant::Pro21));
  if (firstPga || newerWiring || olderWiring) {
    // The PCB uses 0 V for v2.1 and nominally 0.5 V for v2.2/v2.3.
    pinMode(HARDWARE_ID_PIN, INPUT);
    // Arduino calibrates against the unit-wide attenuation on the ESP32.
    analogSetAttenuation(ADC_0db);
    const auto hardwareIdMv = static_cast<unsigned long>(analogReadMilliVolts(HARDWARE_ID_PIN));
    analogSetAttenuation(ADC_11db);
    log_i("Pro hardware ID on GPIO35: %lu mV", hardwareIdMv);
    if (newerWiring) {
      hardware = ObsVariant::Pro22Or23;
    } else if (olderWiring) {
      hardware = ObsVariant::Pro21;
    } else {
      log_w("Second PGA460 did not respond, using hardware ID");
      hardware = hardwareIdMv < 250 ? ObsVariant::Pro21 : ObsVariant::Pro22Or23;
    }
  } else {
    hardware = ObsVariant::Classic;
  }
  log_i("Hardware: %s", obsVariantName());
  return hardware;
}

ObsVariant obsVariant() {
  return hardware;
}

const char* obsVariantName() {
  switch (hardware) {
    case ObsVariant::Pro21: return "OBS Pro v2.1";
    case ObsVariant::Pro22Or23: return "OBS Pro v2.2/v2.3";
    case ObsVariant::Classic: return "OBS Classic";
  }
  return "Unknown OBS";
}

bool isObsPro() {
  return hardware != ObsVariant::Classic;
}

int maxMeasurementDurationUs() {
  return (isObsPro() ? PRO_MAX_DISTANCE_CM : CLASSIC_MAX_DISTANCE_CM) * MICRO_SEC_TO_CM_DIVIDER;
}
