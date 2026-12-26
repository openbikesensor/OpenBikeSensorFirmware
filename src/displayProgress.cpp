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

namespace {
// Each row stores a filled width (0–100), a moving block offset (101–191)
// or UINT8_MAX for no bar. Uploads can display two independent bars.
constexpr uint8_t waitBase = 101;
}

void DisplayDevice::drawProgressBar(uint8_t y, uint32_t current, uint32_t target) {
  const uint8_t width = current >= target ? 100 : (100ULL * current) / target;
  drawProgressBar(y, width);
}

void DisplayDevice::drawProgressBar(uint8_t y, uint8_t progress) {
  stageProgress(y, progress > 100 ? 100 : progress);
  flush();
}

void DisplayDevice::drawWaitBar(uint8_t y, uint16_t tick) {
  const uint8_t position = 45 + 45 * sin(tick / 10.0);
  stageProgress(y, waitBase + position);
  flush();
}

void DisplayDevice::clearProgressBar(uint8_t y) {
  stageProgress(y, UINT8_MAX);
  flush();
}

void DisplayDevice::stageProgress(uint8_t y, uint8_t state) {
  if (y >= 6 || mProgress[y] == state) return;
  const uint8_t previous = mProgress[y];
  const int top = y * 10 + 3;
  if (previous == UINT8_MAX) clearTextLine(y);

  if (previous == UINT8_MAX || state == UINT8_MAX) {
    m_display->setDrawColor(BLACK);
    m_display->drawBox(12, top, 104, 8);
    m_display->setDrawColor(WHITE);
    mDirty.mark({12, top, 104, 8});
    if (state != UINT8_MAX) m_display->drawFrame(12, top, 104, 8);
  }

  auto fill = [&](int offset, int width, uint8_t color) {
    if (width <= 0) return;
    m_display->setDrawColor(color);
    m_display->drawBox(14 + offset, top + 2, width, 4);
    mDirty.mark({14 + offset, top + 2, width, 4});
  };
  if (state < waitBase && previous < waitBase) {
    // Only the edge of a determinate bar changed.
    if (state > previous) fill(previous, state - previous, WHITE);
    else fill(state, previous - state, BLACK);
  } else if (state != UINT8_MAX) {
    if (previous < waitBase) fill(0, previous, BLACK);
    else if (previous != UINT8_MAX) fill(previous - waitBase, 10, BLACK);
    if (state < waitBase) fill(0, state, WHITE);
    else fill(state - waitBase, 10, WHITE);
  }
  m_display->setDrawColor(WHITE);
  mProgress[y] = state;
}
