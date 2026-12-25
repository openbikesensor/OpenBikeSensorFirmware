#pragma once

#include <string>

// SimRa Android checks the device name. Keep GAP and the scan response identical.
inline std::string bleName(std::string name) {
  constexpr char prefix[] = "OpenBikeSensor-";
  if (name.compare(0, sizeof(prefix) - 1, prefix) != 0) {
    name.insert(0, prefix);
  }
  // The legacy scan response needs two bytes for the AD length and type.
  size_t end = 29;
  if (name.size() > end) {
    while ((name[end] & 0xC0) == 0x80) {
      --end;
    }
    name.resize(end);
  }
  return name;
}
