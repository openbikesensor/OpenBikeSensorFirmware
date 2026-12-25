// SPDX-License-Identifier: LGPL-3.0-or-later
#include "gpsUart.h"
#include <esp_log.h>

namespace {
constexpr uart_port_t port = UART_NUM_2;
// Two navigation bursts (~300 B M8, ~500 B Neo6 including NAV-SVINFO).
constexpr int rxSize = 1024;
}

bool GpsUart::begin(int rx, int tx) {
  if (events) {
    if (uart_driver_delete(port) != ESP_OK) return false;
    events = nullptr;
  }
  uart_config_t config{};
  config.baud_rate = 115200;
  config.data_bits = UART_DATA_8_BITS;
  config.parity = UART_PARITY_DISABLE;
  config.stop_bits = UART_STOP_BITS_1;
  config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  config.source_clk = UART_SCLK_DEFAULT;
  if (uart_driver_install(port, rxSize, 0, 20, &events, 0) != ESP_OK) return false;
  if (uart_param_config(port, &config) != ESP_OK ||
      uart_set_pin(port, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
      uart_set_rx_timeout(port, 1) != ESP_OK) {
    uart_driver_delete(port);
    events = nullptr;
    return false;
  }
  return true;
}

bool GpsUart::setBaudRate(uint32_t baud) {
  return events && uart_set_baudrate(port, baud) == ESP_OK;
}

uint32_t GpsUart::baudRate() const {
  uint32_t baud = 0;
  if (events) uart_get_baudrate(port, &baud);
  return baud;
}

size_t GpsUart::available() {
  if (!events) return 0;
  // Drain notifications alongside the receiver, without a separate task.
  uart_event_t event;
  while (xQueueReceive(events, &event, 0) == pdTRUE) {
    if (event.type == UART_BUFFER_FULL || event.type == UART_FIFO_OVF) ++overflowCount;
  }
  size_t count = 0;
  uart_get_buffered_data_len(port, &count);
  return count;
}

int GpsUart::read() {
  uint8_t byte;
  return events && uart_read_bytes(port, &byte, 1, 0) == 1 ? byte : -1;
}

size_t GpsUart::write(const uint8_t *data, size_t length) {
  if (!events) return 0;
  const int sent = uart_write_bytes(port, data, length);
  return sent > 0 ? size_t(sent) : 0;
}

void GpsUart::flush() {
  // uart_flush() would discard received replies. Only wait for TX here.
  if (events && uart_wait_tx_done(port, pdMS_TO_TICKS(1000)) != ESP_OK)
    ESP_LOGW("GPS", "UART transmit timeout");
}
