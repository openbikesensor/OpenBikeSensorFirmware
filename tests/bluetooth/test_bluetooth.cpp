// g++ -std=c++17 -Isrc tests/bluetooth/test_bluetooth.cpp -o /tmp/test_ble && /tmp/test_ble
#include "bluetooth/BleName.h"
#include "bluetooth/ObsOffsets.h"
#include "bluetooth/PassMeasurement.h"
#include <cassert>

int main() {
  const std::array<uint8_t, 4> expectedOffsets{0x34, 0x12, 0xcd, 0xab};
  assert(encodeObsOffsets(0x1234, 0xabcd) == expectedOffsets);

  assert(bleName("OpenBikeSensor-1234") == "OpenBikeSensor-1234");
  assert(bleName("City") == "OpenBikeSensor-City");
  assert(bleName("12345678901234more") == "OpenBikeSensor-12345678901234");
  assert(bleName("1234567890123ä") == "OpenBikeSensor-1234567890123");
  assert(bleName("123456789012äx") == "OpenBikeSensor-123456789012ä");

  constexpr int cm = MICRO_SEC_TO_CM_DIVIDER;
  const uint16_t offsets[] = {10, 30, 50, 70, 90};
  const int32_t left[] = {100 * cm, 90 * cm, 80 * cm, 70 * cm, -1};
  const int32_t right[] = {190 * cm, -1, 0, CLASSIC_MAX_DURATION_US, 120 * cm};
  for (uint16_t i = 0; i < 4; ++i) {
    auto event = passMeasurement(1000, i, 5, offsets, left, right, CLASSIC_MAX_DURATION_US);
    assert(event.timestamp == 1000u + offsets[i]);
    assert(event.left == 100 - 10 * i);
    assert(event.right == 190);
  }
  // A later right echo must not move the event beyond the last left echo.
  auto event = passMeasurement(1000, 4, 5, offsets, left, right, CLASSIC_MAX_DURATION_US);
  assert(event.timestamp == 1070 && event.left == 70 && event.right == 190);
  event = passMeasurement(1000, 0, 1, offsets, left, right + 1, CLASSIC_MAX_DURATION_US);
  assert(event.left == 100 && event.right == MAX_SENSOR_VALUE);
  event = passMeasurement(1000, UINT16_MAX, 0, nullptr, nullptr, nullptr, CLASSIC_MAX_DURATION_US);
  assert(event.timestamp == 1000 && event.left == MAX_SENSOR_VALUE && event.right == MAX_SENSOR_VALUE);
}
