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

#include "DeviceInfoService.h"

const NimBLEUUID DeviceInfoService::SERVICE_UUID = NimBLEUUID((uint16_t)0x180a);
const NimBLEUUID DeviceInfoService::FIRMWARE_VERSION_CHARACTERISTIC_UUID = NimBLEUUID((uint16_t)0x2a26);
const NimBLEUUID DeviceInfoService::MANUFACTURER_NAME_CHARACTERISTIC_UUID = NimBLEUUID((uint16_t)0x2a29);

void DeviceInfoService::setup(NimBLEServer &server) {
  auto *service = server.createService(SERVICE_UUID);
  service->createCharacteristic(
    FIRMWARE_VERSION_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::READ
  )->setValue(OBSVersion);
  service->createCharacteristic(
    MANUFACTURER_NAME_CHARACTERISTIC_UUID, NIMBLE_PROPERTY::READ
  )->setValue("openbikesensor.org");
}
