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

#include "BluetoothManager.h"
#include "BleName.h"

const uint32_t BluetoothManager::HIGH_ADVERTISEMENT_TIME_MS = 60 * 1000;

bool BluetoothManager::init(
  const String &obsName,
  const uint16_t leftOffset, const uint16_t rightOffset,
  std::function<uint8_t()> batteryPercentage,
  const String &trackId) {

  const auto heapBefore = ESP.getFreeHeap();
  const auto name = bleName(obsName.c_str());
  if (!NimBLEDevice::init(name)) {
    log_e("BLE initialization failed");
    return false;
  }
  server = NimBLEDevice::createServer();
  if (!server) {
    log_e("BLE server creation failed");
    return false;
  }
  server->setCallbacks(this, false);

  services.push_back(std::make_unique<DeviceInfoService>());
  services.push_back(std::make_unique<HeartRateService>());
  services.push_back(std::make_unique<BatteryService>(std::move(batteryPercentage)));
  services.push_back(std::make_unique<ObsService>(leftOffset, rightOffset, trackId));

  for (auto &service : services) {
    service->setup(*server);
  }
  if (!server->start()) {
    log_e("BLE server startup failed");
    return false;
  }

  // Legacy ADV: flags (3), OBS (18), Heart Rate (4), interval hint (6).
  // Heart Rate is only a partial list because Battery and Device Info are omitted.
  NimBLEAdvertisementData primary;
  NimBLEAdvertisementData response;
  auto *advertising = server->getAdvertising();
  advertising->enableScanResponse(true);
  if (!primary.setFlags(BLE_HS_ADV_F_DISC_GEN) ||
      !primary.setCompleteServices(ObsService::OBS_SERVICE_UUID) ||
      !primary.setPartialServices(HeartRateService::SERVICE_UUID) ||
      !primary.setPreferredParams(12, 24) || // 15–30 ms in 1.25 ms units
      !response.setName(name) ||
      !advertising->setAdvertisementData(primary) ||
      !advertising->setScanResponseData(response)) {
    log_e("BLE advertising payload failed");
    return false;
  }
  server->advertiseOnDisconnect(true);
  setFastAdvertising();
  if (!advertising->start()) {
    log_e("BLE advertising failed");
    return false;
  }
  log_i("BLE started, free heap %u -> %u bytes, largest block %u bytes",
        heapBefore, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  return true;
}

void BluetoothManager::onConnect(NimBLEServer *, NimBLEConnInfo &) {
  log_i("BTLE connected, free heap %u bytes", ESP.getFreeHeap());
}

void BluetoothManager::onDisconnect(NimBLEServer *, NimBLEConnInfo &, int reason) {
  log_i("BTLE disconnected: %d", reason);
  setFastAdvertising();
}

void BluetoothManager::newSensorValues(const uint32_t millis, const uint16_t leftValues, const uint16_t rightValues) {
  if (hasConnectedClients()) {
    for (auto &service : services) {
      service->newSensorValues(millis, leftValues, rightValues);
    }
  } else if (const auto disconnectedAt = lastDisconnected.load();
             ::millis() - disconnectedAt > HIGH_ADVERTISEMENT_TIME_MS) {
    setSlowAdvertising();
  }
}

void BluetoothManager::newPassEvent(const uint32_t millis, const uint16_t leftValue, const uint16_t rightValue) {
  log_i("BLE new pass event at %d, left: %dcm, right: %dcm", millis, leftValue, rightValue);
  if (hasConnectedClients()) {
    for (auto &service : services) {
      service->newPassEvent(millis, leftValue, rightValue);
    }
  }
}

bool BluetoothManager::hasConnectedClients() {
  return server && server->getConnectedCount() != 0;
}

void BluetoothManager::setFastAdvertising() {
  lastDisconnected = millis();
  server->getAdvertising()->setAdvertisingInterval(32); // 20 ms in 0.625 ms units
  fastAdvertising = true;
}

void BluetoothManager::setSlowAdvertising() {
  if (!fastAdvertising) {
    return;
  }
  auto *advertising = server->getAdvertising();
  if (!advertising->isAdvertising() || !advertising->stop()) {
    return;
  }
  advertising->setAdvertisingInterval(1216); // 760 ms in 0.625 ms units
  if (!advertising->start()) {
    log_e("BLE advertising failed");
    return;
  }
  fastAdvertising = false;
}
