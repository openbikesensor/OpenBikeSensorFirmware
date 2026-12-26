/*
 * Copyright (C) 2019-2021 OpenBikeSensor Contributors
 * Contact: https://openbikesensor.org
 *
 * This file is part of the OpenBikeSensor firmware.
 *
 * The OpenBikeSensor firmware is free software: you can
 * redistribute it and/or modify it under the terms of the GNU
 * Lesser General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * OpenBikeSensor firmware is distributed in the hope that
 * it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with the OpenBikeSensor firmware.  If not,
 * see <http://www.gnu.org/licenses/>.
 */

#include "displays.h"
#include <array>
#ifdef OBS_BMP280
#include <Wire.h>
#else
#include <driver/i2c_master.h>
#endif

#include "displayUpdate.h"
#include "logo.h"

namespace {
constexpr uint8_t oledAddress = 0x3c;
#ifndef OBS_BMP280
// One SSD1306 on the dedicated display bus. Pro v2.1 never opens this bus.
i2c_master_bus_handle_t oledBus;
i2c_master_dev_handle_t oledDevice;
esp_err_t lastError = ESP_OK;

uint8_t oledTransfer(u8x8_t *, uint8_t message, uint8_t count, void *data) {
  // U8g2 splits SSD1306 data into 24-byte blocks plus a control byte.
  static std::array<uint8_t, 32> bytes{};
  static size_t length;
  // U8g2 may keep issuing blocks after a failure. Only flush starts a retry.
  if (lastError != ESP_OK) return 0;
  switch (message) {
    case U8X8_MSG_BYTE_INIT:
    case U8X8_MSG_BYTE_SET_DC:
      return 1;
    case U8X8_MSG_BYTE_START_TRANSFER:
      length = 0;
      return 1;
    case U8X8_MSG_BYTE_SEND:
      if (count > bytes.size() - length) {
        lastError = ESP_ERR_INVALID_SIZE;
        return 0;
      }
      memcpy(bytes.data() + length, data, count);
      length += count;
      return 1;
    case U8X8_MSG_BYTE_END_TRANSFER:
      if (!oledDevice || !length) {
        lastError = ESP_ERR_INVALID_STATE;
        return 0;
      }
      lastError = i2c_master_transmit(oledDevice, bytes.data(), length, DisplayDevice::i2cTimeoutMs);
      return lastError == ESP_OK;
    default:
      return 0;
  }
}

void startOledBus() {
  i2c_master_bus_config_t config{};
  config.i2c_port = I2C_NUM_0;
  config.sda_io_num = GPIO_NUM_21;
  config.scl_io_num = GPIO_NUM_22;
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;
  config.flags.enable_internal_pullup = true;
  if (!oledBus) {
    lastError = i2c_new_master_bus(&config, &oledBus);
    if (lastError != ESP_OK) return;
  }
  i2c_device_config_t device{};
  device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  device.device_address = oledAddress;
  device.scl_speed_hz = DisplayDevice::i2cClockHz;
  lastError = i2c_master_bus_add_device(oledBus, &device, &oledDevice);
}

bool probeOled() {
  if (!oledDevice) startOledBus();
  if (lastError == ESP_OK) {
    lastError = i2c_master_probe(oledBus, oledAddress, DisplayDevice::i2cTimeoutMs);
  }
  return lastError == ESP_OK;
}
#endif

// SPI has no acknowledgement. The shared Wire driver does not propagate
// endTransmission status through U8g2. Only the dedicated bus reports it.
bool transferOk() {
#ifdef OBS_BMP280
  return true;
#else
  return lastError == ESP_OK;
#endif
}
}

int DisplayDevice::i2cError() const {
#ifdef OBS_BMP280
  return Wire.getWriteError();
#else
  return lastError;
#endif
}

DisplayDevice::DisplayDevice(ObsVariant variant) {
  mOled = variant != ObsVariant::Pro21;
  mFlipped = mOled;
  mContrast = variant == ObsVariant::Pro21 ? 112 : 74;
  if (variant == ObsVariant::Pro21) {
    static U8G2_ST7567_JLX12864_F_4W_HW_SPI lcd(U8G2_R0, 12, 27, 4);
    m_display = &lcd;
  } else {
#ifdef OBS_BMP280
    // Adafruit BusIO owns Wire here. Never install two drivers on GPIO21/22.
    Wire.begin();
    Wire.setClock(i2cClockHz);
    Wire.setTimeOut(i2cTimeoutMs);
    Wire.beginTransmission(oledAddress);
    mStartupAck = Wire.endTransmission() == 0;
    static U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
#else
    mStartupAck = probeOled();
    static U8G2 oled;
    u8g2_Setup_ssd1306_i2c_128x64_noname_f(oled.getU8g2(), U8G2_R0, oledTransfer, u8x8_gpio_and_delay_arduino);
    u8x8_SetPin_HW_I2C(oled.getU8x8(), U8X8_PIN_NONE, U8X8_PIN_NONE, U8X8_PIN_NONE);
#endif
    if (!mStartupAck) log_w("Display not found");
    m_display = &oled;
  }
  m_display->setFontPosTop();
  m_display->setFontMode(1);
  m_display->setDrawColor(WHITE);
  clear();
}

void DisplayDevice::flush() {
  if (mSleeping || mDirty.empty() || !mRecovery.due(millis())) return;
#ifndef OBS_BMP280
  if (mRecovery.pending()) {
    lastError = ESP_OK;
    mNeedsInit |= mRecovery.needsInit();
    if (mNeedsInit) probeOled();
  }
#endif
  if (transferOk() && mNeedsInit) {
    // begin() also clears the buffer, losing updates made during backoff.
    // Only the dedicated OLED retries. It has no reset pin, so avoid U8g2's
    // three 100 ms GPIO reset waits on a warm retry. Keep power-up delays.
    auto &gpio = m_display->getU8x8()->gpio_and_delay_cb;
    const auto savedGpio = gpio;
    if (mRecovery.pending()) gpio = u8x8_dummy_cb;
    m_display->initDisplay();
    gpio = savedGpio;
    m_display->setFlipMode(mFlipped);
    m_display->setContrast(mContrast);
    m_display->sendF("c", mInverted ? 0xa7 : 0xa6);
    m_display->setPowerSave(0);
    mNeedsInit = !transferOk();
  }
  const bool full = mDirty.full();
  const uint32_t started = micros();
  const bool sent = transferOk() && display::transfer(mDirty, [&] {
        m_display->updateDisplay();
        return transferOk();
      }, [&](unsigned x, unsigned y, unsigned width) {
        m_display->updateDisplayArea(x, y, width, 1);
        return transferOk();
      });
  if (sent) {
    mRecovery.synced(millis(), micros() - started, full);
  } else {
    mDirty.markAll();
    mRecovery.failed(millis(), i2cError());
  }
}

uint32_t DisplayDevice::testTransfer() {
  if (mSleeping || mRecovery.pending()) return 0;
  mDirty.markAll();
  flush();
  return mRecovery.pending() ? 0 : mRecovery.stats().fullUs;
}

void DisplayDevice::service() {
  if (mRecovery.pending()) flush();
}

void DisplayDevice::applyInversion() {
  if (!mRecovery.pending()) {
    m_display->sendF("c", mInverted ? 0xa7 : 0xa6);
    if (transferOk()) return;
  }
  mNeedsInit = true;
  mDirty.markAll();
  flush();
}

void DisplayDevice::flipScreen() {
  mFlipped = !mFlipped;
  if (!mRecovery.pending()) m_display->setFlipMode(mFlipped);
  if (mRecovery.pending() || !transferOk()) mNeedsInit = true;
  mDirty.markAll();
  flush();
}

void DisplayDevice::enterPowerSave() {
  mSleeping = true;
  m_display->setPowerSave(1);
}

void DisplayDevice::resetBuffer() {
  m_display->clearBuffer();
  for (auto &column : grid) {
    for (auto &cell : column) cell.text = "";
  }
  for (auto &bar : mProgress) bar = UINT8_MAX;
  mRiding = false;
  mDirty.markAll();
}

void DisplayDevice::clear() {
  resetBuffer();
  flush();
}

void DisplayDevice::showLogo(const char *version) {
  resetBuffer();
  // The original bitmap contains the logo in its left 64 columns.
  m_display->drawXBMP(32, 0, OBSLogo_width, 55, OBSLogo + 4 * (OBSLogo_width / 8));
  m_display->setFont(SMALL_FONT);
  m_display->drawStr(std::max(0, (128 - int(m_display->getStrWidth(version))) / 2), 55, version);
  flush();
}

void DisplayDevice::startupIcon(unsigned slot, const uint8_t *icon, const char *error) {
  const int left = slot < 3 ? 8 : 104;
  const int top = (slot % 3) * 18;
  m_display->setDrawColor(BLACK);
  m_display->drawBox(left, top, 16, 16);
  m_display->setDrawColor(WHITE);
  m_display->drawXBMP(left, top, 16, 16, icon);
  mDirty.mark({left, top, 16, 16});
  if (error) {
    m_display->setDrawColor(BLACK);
    m_display->drawBox(0, 54, 128, 10);
    m_display->setDrawColor(WHITE);
    m_display->setFont(SMALL_FONT);
    m_display->drawStr(4, 55, error);
    mDirty.mark({0, 54, 128, 10});
  }
  flush();
}

void DisplayDevice::showNetwork(const uint8_t *icon, const String &ssid, const String &ip, bool ap) {
  resetBuffer();
  m_display->drawXBMP(0, 0, 16, 16, icon);
  if (ssid.length() > 15) {
    // The device AP name ends with its unique identifier.
    m_display->setFont(u8g2_font_5x7_tr);
    m_display->drawStr(19, 0, ssid.substring(0, 21).c_str());
    m_display->drawStr(19, 8, ssid.substring(21).c_str());
  } else {
    m_display->setFont(u8g2_font_7x13B_tr);
    m_display->drawStr(19, 1, ssid.c_str());
  }
  m_display->setFont(u8g2_font_7x13B_tr);
  m_display->drawStr(4, 16, ip.c_str());
  // Keep the bottom rows available for authentication and progress.
  if (ap) stageText(0, 3, "AP pass: 12345678", SMALL_FONT);
  flush();
}

void DisplayDevice::showPin(const String &pin) {
  stageText(0, 3, "PIN", SMALL_FONT);
  const bool digits = pin.length() <= 8 && strspn(pin.c_str(), "0123456789") == pin.length();
  stageText(1, 3, pin, digits ? u8g2_font_logisoso18_tr : u8g2_font_7x13B_tr);
  flush();
}

void DisplayDevice::stageText(int x, int y, const String &text, const uint8_t *font) {
  if (x < 0 || x >= 4 || y < 0 || y >= 6) return;
  if (!text.isEmpty()) {
    if (mRiding) {
      // Pro 2.1 shutdown prompt replaces the whole lower row until dismissed.
      mRiding = false;
      m_display->setDrawColor(BLACK);
      m_display->drawBox(0, 40, 128, 24);
      m_display->setDrawColor(WHITE);
      mDirty.mark({0, 40, 128, 24});
    }
    stageProgress(y, UINT8_MAX);
  }
  Cell &cell = grid[x][y];
  if (cell.text == text && (text.isEmpty() || cell.font == font)) return;
  const int top = y * 10 + 1;
  // Legacy labels have variable widths and may span several grid columns.
  auto draw = [&](uint8_t color) {
    if (cell.text.isEmpty()) return;
    // Drop the grid inset for the PIN so eight 12 px digits fit from x=30.
    const int left = x * 30 + (cell.font == u8g2_font_logisoso18_tr ? 0 : 8);
    m_display->setFont(cell.font);
    m_display->setDrawColor(color);
    m_display->drawStr(left, top, cell.text.c_str());
    mDirty.mark({left - 2, top - 4, 128, m_display->getMaxCharHeight() + 6});
  };
  draw(BLACK);
  cell.text = text;
  cell.font = font;
  draw(WHITE);
  m_display->setDrawColor(WHITE);
}

void DisplayDevice::showTextOnGrid(int x, int y, const String &text) {
  stageText(x, y, text, SMALL_FONT);
  flush();
}

void DisplayDevice::cleanGridCell(int x, int y) {
  stageText(x, y, "", SMALL_FONT);
}

void DisplayDevice::clearTextLine(uint8_t y) {
  for (int x = 0; x < 4; ++x) cleanGridCell(x, y);
}

void DisplayDevice::showValues(const display::MeasurementData &data) {
  if (mOled) { // SSD1306 only
    const uint8_t contrast = data.stopped && (data.options & display::DimStopped) ? 8 :
                             data.night ? 30 : 74;
    if (contrast != mContrast) {
      mContrast = contrast;
      if (!mRecovery.pending()) m_display->setContrast(contrast);
      if (mRecovery.pending() || !transferOk()) {
        mNeedsInit = true;
        mDirty.markAll();
      }
    }
  }
  if (!mRiding || data.options != mPrevious.options) resetBuffer();
  display::drawMeasurement(*m_display, mDirty, data, mRiding ? &mPrevious : nullptr);
  mPrevious = data;
  mRiding = true;
  flush();
}
