// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "obsimprov.h"
#include <cstring>

// One owner for UART0, including during boot. Once an Improv frame starts,
// its length and checksum delimit the payload, even if it contains text or LF.
class ConfigSerial {
 public:
  // Return true for a single snapshot, coalescing requests before readiness.
  bool poll(Stream &port, ObsImprov &improv, bool ready) {
    improv.processPending();
    while (port.available()) {
      const char c = port.read();
      const bool binary = improv.inFrame();
      improv.handle(c);
      if (binary || improv.inFrame()) {
        length = 0;
      } else if (c == '\n') {
        if (length && line[length - 1] == '\r') --length;
        if (matches("OBS SELFTEST")) pending = true;
        if (matches("OBS CAPABILITIES")) {
          const char *reply = ready
            ? "OBS CAPABILITIES {\"selftest\":1,\"ready\":true}\n"
            : "OBS CAPABILITIES {\"selftest\":1,\"ready\":false}\n";
          port.write(reinterpret_cast<const uint8_t *>(reply), strlen(reply));
          port.flush();
        }
        length = 0;
      } else if (length < sizeof(line)) {
        line[length++] = c;
      }
    }
    if (!pending || !ready) return false;
    pending = false;
    return true;
  }

 private:
  char line[sizeof("OBS CAPABILITIES\r")]{};
  size_t length = 0;
  bool pending = false;

  bool matches(const char *text) const {
    return length == strlen(text) && memcmp(line, text, length) == 0;
  }
};
