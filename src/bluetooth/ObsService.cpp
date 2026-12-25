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

#include "ObsService.h"

const NimBLEUUID ObsService::OBS_SERVICE_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000000");
const NimBLEUUID ObsService::OBS_TIME_CHARACTERISTIC_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000001");
const NimBLEUUID ObsService::OBS_DISTANCE_CHARACTERISTIC_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000002");
const NimBLEUUID ObsService::OBS_BUTTON_CHARACTERISTIC_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000003");
const NimBLEUUID ObsService::OBS_OFFSET_CHARACTERISTIC_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000004");
const NimBLEUUID ObsService::OBS_TRACK_ID_CHARACTERISTIC_UUID = NimBLEUUID("1FE7FAF9-CE63-4236-0004-000000000005");

ObsService::ObsService(uint16_t leftOffset, uint16_t rightOffset, const String &trackId)
  : mOffsets{leftOffset, rightOffset}, mTrackId(trackId) {}

void ObsService::onRead(NimBLECharacteristic *characteristic, NimBLEConnInfo &) {
  characteristic->setValue(static_cast<uint32_t>(millis()));
}

void ObsService::setup(NimBLEServer &server) {
  auto *service = server.createService(OBS_SERVICE_UUID);

  auto time = service->createCharacteristic(
    OBS_TIME_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::READ);
  time->setCallbacks(this);

  mDistanceCharacteristic = service->createCharacteristic(
    OBS_DISTANCE_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::NOTIFY);
  mButtonCharacteristic = service->createCharacteristic(
    OBS_BUTTON_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::NOTIFY);

  auto offset = service->createCharacteristic(
    OBS_OFFSET_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::READ);
  offset->setValue(reinterpret_cast<const uint8_t *>(mOffsets), sizeof(mOffsets));

  service->createCharacteristic(
    OBS_TRACK_ID_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::READ
  )->setValue(mTrackId.c_str());
}

void ObsService::newSensorValues(uint32_t millis, uint16_t leftValue, uint16_t rightValue) {
  sendEventData(*mDistanceCharacteristic, millis, leftValue, rightValue);
}

void ObsService::newPassEvent(uint32_t millis, uint16_t leftValue, uint16_t rightValue) {
  sendEventData(*mButtonCharacteristic, millis, leftValue, rightValue);
}

void ObsService::sendEventData(NimBLECharacteristic &characteristic, uint32_t millis, uint16_t leftValue, uint16_t rightValue) {
  uint8_t event[8];
  memcpy(event, &millis, sizeof(millis));
  if (leftValue == MAX_SENSOR_VALUE) {
    leftValue = 0xffff;
  }
  memcpy(&event[4], &leftValue, sizeof(leftValue));
  if (rightValue == MAX_SENSOR_VALUE) {
    rightValue = 0xffff;
  }
  memcpy(&event[6], &rightValue, sizeof(rightValue));
  characteristic.setValue(event, 8);
  characteristic.notify();
}
