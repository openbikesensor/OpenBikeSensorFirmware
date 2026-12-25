#pragma once

#include "../variant.h"

struct PassMeasurement {
  uint32_t timestamp;
  uint16_t left;
  uint16_t right;
};

inline PassMeasurement passMeasurement(uint32_t start, uint16_t index, uint16_t count,
                                       const uint16_t *offsets, const int32_t *left,
                                       const int32_t *right, int maximumDuration) {
  // A press before the first result can give an index of UINT16_MAX.
  if (index >= count) {
    return {start, MAX_SENSOR_VALUE, MAX_SENSOR_VALUE};
  }
  const auto valid = [maximumDuration](int32_t duration) {
    return duration >= MIN_DURATION_MICRO_SEC && duration < maximumDuration;
  };
  const auto cm = [valid](int32_t duration) -> uint16_t {
    if (!valid(duration)) {
      return MAX_SENSOR_VALUE;
    }
    return static_cast<uint16_t>(duration / MICRO_SEC_TO_CM_DIVIDER);
  };

  // The left echo sets the event time. The alternating right echo can still
  // be open, so look back only within this interval and never past the left.
  if (index > 0 && !valid(left[index]) && valid(left[index - 1])) {
    --index;
  }
  uint16_t rightIndex = index;
  while (rightIndex > 0 && !valid(right[rightIndex])) {
    --rightIndex;
  }
  return {start + offsets[index], cm(left[index]), cm(right[rightIndex])};
}
