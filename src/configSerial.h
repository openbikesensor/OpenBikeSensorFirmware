// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "obsimprov.h"
#include <array>
#include <string_view>

// One owner for UART0, including during boot. Once an Improv frame starts,
// its length and checksum delimit the payload, even if it contains text or LF.
class ConfigSerial {
 public:
  // Return true for a single snapshot, coalescing requests before readiness.
  bool poll(Stream &port, ObsImprov &improv, bool ready) {
    improv.processPending();
    while (port.available()) {
      const int value = port.read();
      if (value < 0) break;
      const char c = static_cast<char>(value);
      const bool binary = improv.inFrame();
      improv.handle(c);
      if (binary || improv.inFrame()) {
        length = 0;
      } else if (c == '\n') {
        if (length && line[length - 1] == '\r') --length;
        const std::string_view command(line.data(), length);
        if (command == "OBS SELFTEST") pending = true;
        if (command == "OBS CAPABILITIES") {
          const std::string_view reply = ready
            ? "OBS CAPABILITIES {\"selftest\":1,\"ready\":true}\n"
            : "OBS CAPABILITIES {\"selftest\":1,\"ready\":false}\n";
          port.write(reinterpret_cast<const uint8_t *>(reply.data()), reply.size());
          port.flush();
        }
        length = 0;
      } else if (length < line.size()) {
        line[length++] = c;
      }
    }
    if (!pending || !ready) return false;
    pending = false;
    return true;
  }

 private:
  // Keep an extra byte so oversized commands cannot match a valid prefix.
  std::array<char, sizeof("OBS CAPABILITIES\r")> line{};
  size_t length = 0;
  bool pending = false;
};
