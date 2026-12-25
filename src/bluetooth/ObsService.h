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

#ifndef OPENBIKESENSORFIRMWARE_OBSSERVICE_H
#define OPENBIKESENSORFIRMWARE_OBSSERVICE_H

#include "_IBluetoothService.h"
#include "ObsOffsets.h"


class ObsService : public IBluetoothService, private NimBLECharacteristicCallbacks {
  public:
    static const NimBLEUUID OBS_SERVICE_UUID;
    ObsService(uint16_t leftOffset, uint16_t rightOffset, const String &trackId);
    void setup(NimBLEServer &server) override;
    void newSensorValues(uint32_t millis, uint16_t leftValue, uint16_t rightValue) override;
    void newPassEvent(uint32_t millis, uint16_t leftValue, uint16_t rightValue) override;

  private:
    void onRead(NimBLECharacteristic *characteristic, NimBLEConnInfo &) override;

    NimBLECharacteristic *mDistanceCharacteristic;
    NimBLECharacteristic *mButtonCharacteristic;
    const std::array<uint8_t, 4> mOffsets;
    const String mTrackId;

    static const NimBLEUUID OBS_TIME_CHARACTERISTIC_UUID;
    static const NimBLEUUID OBS_DISTANCE_CHARACTERISTIC_UUID;
    static const NimBLEUUID OBS_BUTTON_CHARACTERISTIC_UUID;
    static const NimBLEUUID OBS_OFFSET_CHARACTERISTIC_UUID;
    static const NimBLEUUID OBS_TRACK_ID_CHARACTERISTIC_UUID;
    static void sendEventData(NimBLECharacteristic &characteristic,
                              uint32_t millis, uint16_t leftValue, uint16_t rightValue);

};

#endif
