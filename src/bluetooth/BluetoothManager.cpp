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
#include <esp_bt.h>

const uint32_t BluetoothManager::HIGH_ADVERTISEMENT_TIME_MS = 60 * 1000;

void BluetoothManager::init(
  const String &obsName,
  const uint16_t leftOffset, const uint16_t rightOffset,
  std::function<uint8_t()> batteryPercentage,
  const String &trackId) {

  ESP_ERROR_CHECK_WITHOUT_ABORT(
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));
  auto status = BLE.begin(obsName);
  if (!status) {
    log_e("BLE initialization failed: %s", status.toString());
    return;
  }
  server = BLE.createServer();
  if (!server) {
    log_e("BLE server creation failed");
    return;
  }

  server.onConnect([](BLEServer &, const BLEConnInfo &) {
    log_i("BTLE connected!");
  });
  server.onDisconnect([this](BLEServer &, const BLEConnInfo &, uint8_t) {
    log_i("BTLE disconnected!");
    lastDisconnected = millis();
    setFastAdvertising();
  });

  services.push_back(std::make_unique<DeviceInfoService>());
  services.push_back(std::make_unique<HeartRateService>());
  services.push_back(std::make_unique<BatteryService>(std::move(batteryPercentage)));
  services.push_back(std::make_unique<ObsService>(leftOffset, rightOffset, trackId));

  for (auto &service : services) {
    service->setup(server);
  }
  status = server.start();
  if (!status) {
    log_e("BLE server startup failed: %s", status.toString());
    return;
  }

  auto advertising = server.getAdvertising();
  advertising.setName(obsName);
  // The service UUIDs and connection interval fill the legacy payload.
  advertising.setScanResponse(true);
  for (auto &service : services) {
    if (service->shouldAdvertise()) {
      advertising.addServiceUUID(service->getService().getUUID());
    }
  }
  advertising.setMinPreferred(0x06);
  advertising.setMaxPreferred(0x12);
}

void BluetoothManager::activateBluetooth() {
  if (!server || !server.isStarted()) {
    return;
  }
  lastDisconnected = millis();
  setFastAdvertising();
  server.advertiseOnDisconnect(true);
  auto status = server.startAdvertising();
  if (!status) {
    log_e("BLE advertising failed: %s", status.toString());
  }
}

void BluetoothManager::deactivateBluetooth() const {
  if (server) {
    auto activeServer = server;
    activeServer.advertiseOnDisconnect(false);
    activeServer.stopAdvertising();
  }
}

void BluetoothManager::disconnectDevice() const {
  if (server) {
    auto activeServer = server;
    for (const auto &connection : activeServer.getConnections()) {
      activeServer.disconnect(connection.getHandle());
    }
  }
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
  return server && server.getConnectedCount() != 0;
}

void BluetoothManager::setFastAdvertising() {
  server.getAdvertising().setInterval(30, 50);
  fastAdvertising = true;
}

void BluetoothManager::setSlowAdvertising() {
  if (fastAdvertising) {
    auto advertising = server.getAdvertising();
    if (!advertising.isAdvertising()) {
      return;
    }
    log_i("Decreasing BTLE advertisement interval.");
    advertising.stop();
    advertising.setInterval(500, 800);
    advertising.start();
    fastAdvertising = false;
  }
}
