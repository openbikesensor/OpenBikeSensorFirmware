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

#ifndef OBS_DISPLAYS_H
#define OBS_DISPLAYS_H

#include <Arduino.h>
#include <U8g2lib.h>

#include "fonts/fonts.h"
#include "displayTiles.h"
#include "displayRecovery.h"
#include "displayMeasurement.h"

#define BLACK 0
#define WHITE 1
#define SMALL_FONT OpenSans_Regular_7
#define MEDIUM_FONT OpenSans_Regular_14

class DisplayDevice {
 public:
  explicit DisplayDevice(ObsVariant variant);
  static constexpr uint32_t i2cClockHz = 400000;
  static constexpr uint16_t i2cTimeoutMs = 50;
  int i2cError() const;
  bool startupAck() const { return mStartupAck; }
  void service();
  const display::Recovery &diagnostics() const { return mRecovery; }
  const uint8_t *frame() const { return m_display->getBufferPtr(); }
  uint32_t testTransfer();
  void invert() { mInverted = true; applyInversion(); }
  void normalDisplay() { mInverted = false; applyInversion(); }
  void flipScreen();
  void enterPowerSave();
  void highlight(uint32_t duration = 500);

  void clear();
  void showLogo();
  void showValues(const display::MeasurementData &data);
  void drawProgressBar(uint8_t y, uint32_t current, uint32_t target);
  void drawProgressBar(uint8_t y, uint8_t progress);
  void drawWaitBar(uint8_t y, uint16_t tick);
  void clearProgressBar(uint8_t y);

  // Legacy startup and server layout.
  uint8_t currentLine() const { return mCurrentLine; }
  uint8_t startLine() { return mCurrentLine = 0; }
  uint8_t newLine();
  void showTextOnGrid(int x, int y, const String &text, const uint8_t *font = SMALL_FONT);
  void clearTextLine(uint8_t y);
  void cleanGridCell(int x, int y);

 private:
  U8G2 *m_display;
  display::DirtyTiles mDirty;
  display::Recovery mRecovery;
  bool mStartupAck = false;
  bool mNeedsInit = true;
  bool mSleeping = false;
  bool mInverted = false;
  bool mFlipped;
  uint8_t mContrast;
  uint32_t mHighlightTill = 0;
  bool mHighlighted = false;
  void applyInversion();
  void flush();
  void resetBuffer();

  display::MeasurementData mPrevious{};
  bool mRiding = false;
  uint8_t mProgress[6] = {255, 255, 255, 255, 255, 255};
  void stageProgress(uint8_t y, uint8_t state);

  struct Cell {
    String text;
    const uint8_t *font = nullptr;
  };
  Cell grid[4][6];
  uint8_t mCurrentLine = 0;
  void stageText(int x, int y, const String &text, const uint8_t *font);
};

#endif
