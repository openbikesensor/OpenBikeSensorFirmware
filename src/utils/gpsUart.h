// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <driver/uart.h>

// UART2 belongs to GPS for the lifetime of the firmware. The USB console
// remains on UART0 for logging, Improv and transparent GPS forwarding.
class GpsUart {
public:
  bool begin(int rx, int tx);
  bool setBaudRate(uint32_t baud);
  uint32_t baudRate() const;
  size_t available();
  int read();
  size_t write(const uint8_t *data, size_t length);
  void flush();
  uint32_t overflows() const { return overflowCount; }

private:
  QueueHandle_t events = nullptr;
  uint32_t overflowCount = 0;
};
