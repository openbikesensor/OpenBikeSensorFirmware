#pragma once

#include <array>
#include <stdint.h>

// The OBS offset characteristic carries two little-endian centimetre values.
constexpr std::array<uint8_t, 4> encodeObsOffsets(uint16_t left, uint16_t right) {
  return {static_cast<uint8_t>(left), static_cast<uint8_t>(left >> 8),
          static_cast<uint8_t>(right), static_cast<uint8_t>(right >> 8)};
}
