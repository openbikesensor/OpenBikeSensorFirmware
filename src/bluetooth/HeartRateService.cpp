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

#include "HeartRateService.h"

const unsigned long measurementInterval = 500;

const BLEUUID HeartRateService::SERVICE_UUID = BLEUUID((uint16_t)0x180d);

void HeartRateService::setup(BLEServer &server) {
  mService = server.createService(SERVICE_UUID);
  mHeartRateMeasurement = mService.createCharacteristic(
    BLEUUID((uint16_t)0x2a37), BLEProperty::Notify, BLEPermission::None);
  mValue[0] = mValue[1] = mValue[2] = 0;
  mHeartRateMeasurement.setValue(mValue, 2);

  mCollectionStartTime = millis();
}

bool HeartRateService::shouldAdvertise() {
  return true;
}

BLEService HeartRateService::getService() const {
  return mService;
}

void HeartRateService::newSensorValues(
    const uint32_t millis, const uint16_t leftValue, const uint16_t rightValue) {
  if (leftValue < mMinimumDistance) {
    mMinimumDistance = leftValue;
  }
  if ((millis - mCollectionStartTime) < measurementInterval) {
    return;
  }

  if (mHeartRateMeasurement.getSubscribedCount() != 0) {
    mValue[0] = mMinimumDistance <= UINT8_MAX ? 0 : 1; // 8/16 bit data no other flags set;
    mValue[1] = mMinimumDistance & 0xFFu;
    mValue[2] = mMinimumDistance >> 8u;
    mHeartRateMeasurement.setValue(mValue, mMinimumDistance <= UINT8_MAX ? 2 : 3);
    mHeartRateMeasurement.notify();
  }

  // Reset values
  mMinimumDistance = MAX_SENSOR_VALUE;
  mCollectionStartTime = millis;
}
