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

#include <WiFi.h>
#include "obsimprov.h"

const char *ObsImprov::HEADER = "IMPROV\01";
const uint8_t ObsImprov::HEADER_LENGTH = 7;

static const uint8_t SEPARATOR = 0x0A;

void ObsImprov::setDeviceInfo(const std::string &firmwareName,
                              const std::string &firmwareVersion,
                              const std::string &hardwareVariant,
                              const std::string &deviceName) {
  mFirmwareName.assign(firmwareName);
  mFirmwareVersion.assign(firmwareVersion);
  mHardwareVariant.assign(hardwareVariant);
  mDeviceName.assign(deviceName);
}

void ObsImprov::handle() {
  processPending();
  while (mSerial->available() > 0) {
    const int value = mSerial->read();
    if (value < 0) break;
    handle(static_cast<char>(value));
  }
}

void ObsImprov::processPending() {
  if (!mStarting && !mPending.empty()) {
    handleImprovMessage(std::move(mPending));
    mPending.clear();
  }
}

void ObsImprov::handle(char c) {
  if (mHeaderPos < HEADER_LENGTH) {
    if (c == HEADER[mHeaderPos]) {
      mHeaderPos++;
    } else {
      mHeaderPos = (c == HEADER[0]) ? 1 : 0;
    }
  } else {
    mBuffer.push_back(c);
    handleImprovBody();
  }
}

bool ObsImprov::isActive() const {
  return mImprovActive;
}

void ObsImprov::handleImprovBody() {
  if (isCompleteImprovMessage(mBuffer)) {
    if (isValidImprovMessage(mBuffer)) {
      mImprovActive = true;
      handleImprovMessage(mBuffer);
      if (mSerial->peek() == SEPARATOR) {
        mSerial->read();
      }
    } else {
      log_w("ignoring invalid message.");
    }
    mHeaderPos = 0;
    mBuffer.clear();
  } else if (mBuffer.size() > 258) {
    log_w("Garbage data on serial, ignoring.");
    mHeaderPos = 0;
    mBuffer.clear();
  }
}

bool ObsImprov::validHostname(const std::string &name) {
  // Arduino-ESP32 stores the default hostname in a 32-byte buffer including NUL.
  if (name.empty() || name.size() > 31 || name.front() == '-' || name.back() == '-') return false;
  for (char c : name) {
    if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
        !(c >= '0' && c <= '9') && c != '-') return false;
  }
  return true;
}

void ObsImprov::handleImprovMessage(std::vector<uint8_t> buffer) {
  const auto type = buffer[static_cast<int>(Offset::TYPE)];
  if (type != static_cast<int>(Type::RPC_COMMAND)) {
    log_w("Unsupported improv message type 0x%02x ignored.", type);
    return;
  }
  if (buffer[1] < 2 || buffer[3] != buffer[1] - 2) {
    sendErrorState(Error::INVALID_RPC);
    return;
  }
  const auto command = static_cast<Command>(buffer[2]);
  if (mStarting && (command == Command::WIFI_SETTINGS || command == Command::GET_WIFI_NETWORKS ||
                    (command == Command::HOSTNAME && buffer[3]))) {
    // Keep reading status queries without overwriting an earlier request.
    if (mPending.empty()) mPending = std::move(buffer);
    else sendErrorState(Error::UNKNOWN);
    return;
  }
  sendErrorState(Error::NONE);
  switch (command) {
    case Command::WIFI_SETTINGS:
      handleRpcWifiSettings(buffer);
      break;
    case Command::GET_CURRENT_STATE:
      handleRpcGetCurrentState();
      break;
    case Command::GET_DEVICE_INFO:
      sendResult(command, {mFirmwareName, mFirmwareVersion, mHardwareVariant, mDeviceName});
      break;
    case Command::GET_WIFI_NETWORKS:
      handleRpcGetWifiNetworks();
      break;
    case Command::HOSTNAME: {
      // Unlike WIFI_SETTINGS, the name is the entire RPC data payload.
      const std::string name(buffer.begin() + 4, buffer.end() - 1);
      if (!name.empty() && !validHostname(name)) {
        sendErrorState(Error::BAD_HOSTNAME);
        break;
      }
      const auto effective = mHostname(name);
      if (effective.empty()) sendErrorState(Error::UNKNOWN);
      else sendResult(command, {effective});
      break;
    }
    case Command::DEVICE_NAME:
      // GET_DEVICE_INFO field four is the stable eFuse-based OBS identifier.
      if (buffer[3]) sendErrorState(Error::INVALID_RPC);
      else sendResult(command, {mDeviceName});
      break;
    case Command::GET_NETWORK_STATE:
      sendNetworkResult(Command::GET_NETWORK_STATE, deviceUrl());
      break;
    default:
      sendErrorState(Error::UNKNOWN_RPC);
  }
}

void ObsImprov::handleRpcGetCurrentState() const {
  const auto url = deviceUrl();
  sendCurrentState(url.empty() ? State::READY : State::PROVISIONED);
  if (!url.empty()) sendNetworkResult(Command::GET_CURRENT_STATE, url);
}

void ObsImprov::handleRpcWifiSettings(std::vector<uint8_t> &buffer) const {
  // Both length-prefixed strings must fit exactly before the checksum.
  if (buffer[3] < 2 || buffer[4] > buffer[3] - 2 ||
      buffer[5 + buffer[4]] != buffer[3] - 2 - buffer[4]) {
    sendErrorState(Error::INVALID_RPC);
    return;
  }
  const std::string ssid((char *) &buffer.data()[5], (size_t) buffer.data()[4]);
  const std::string password((char *) &buffer.data()[6 + buffer[4]], (size_t) buffer.data()[5 + buffer[4]]);
  log_i("received wifi ssid: %s.", ssid.c_str());
  sendCurrentState(State::PROVISIONING);
  if (mInitWifi(ssid, password)) {
    sendCurrentState(State::PROVISIONED);
    sendNetworkResult(Command::WIFI_SETTINGS, deviceUrl());
  } else {
    sendErrorState(Error::UNABLE_TO_CONNECT);
  }
}

void ObsImprov::handleRpcGetWifiNetworks() const {
  const int count = WiFi.scanNetworks();
  for (int i = 0; i < count; ++i) {
    sendResult(Command::GET_WIFI_NETWORKS, {WiFi.SSID(i).c_str(), String(WiFi.RSSI(i)).c_str(),
                                          WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "NO" : "YES"});
  }
  WiFi.scanDelete();
  sendResult(Command::GET_WIFI_NETWORKS, {});
}

void ObsImprov::sendCurrentState(State state) const {
  std::vector<uint8_t> response;
  response.push_back(static_cast<int>(Type::CURRENT_STATE));
  response.push_back(0x01 /* LENGTH */);
  response.push_back(static_cast<int>(state));
  sendPayload(mSerial, response);
}

void ObsImprov::sendErrorState(Error error) const {
  std::vector<uint8_t> response;
  response.push_back(static_cast<int>(Type::ERROR_STATE));
  response.push_back(0x01 /* LENGTH */);
  response.push_back(static_cast<int>(error));
  sendPayload(mSerial, response);
}

void ObsImprov::sendNetworkResult(Command cmd, const std::string &url) const {
  if (cmd == Command::GET_NETWORK_STATE) {
    // Decimal bitmask: WiFi supported (2), station connected (1).
    if (url.empty()) sendResult(cmd, {"2"});
    else sendResult(cmd, {"3", url});
  } else if (url.empty()) {
    sendResult(cmd, {});
  } else {
    sendResult(cmd, {url});
  }
}

void ObsImprov::sendResult(Command command, std::initializer_list<std::string> fields) const {
  std::vector<uint8_t> response{uint8_t(Type::RPC_RESULT), 0, uint8_t(command), 0};
  for (const auto &field : fields) {
    // The one-byte payload length includes command, data length and each field prefix.
    const size_t payloadSize = response.size() - 2;
    if (field.size() >= UINT8_MAX - payloadSize) {
      sendErrorState(Error::UNKNOWN);
      return;
    }
    response.push_back(static_cast<uint8_t>(field.size()));
    response.insert(response.end(), field.begin(), field.end());
  }
  response[static_cast<int>(Offset::LENGTH)] = static_cast<uint8_t>(response.size() - 2);
  response[static_cast<int>(Offset::RPC_DATA_LENGTH)] = static_cast<uint8_t>(response.size() - 4);
  sendPayload(mSerial, response);
}

void ObsImprov::sendPayload(Stream *stream, std::vector<uint8_t> payload) const {
  stream->flush();

  std::vector<uint8_t> out;
  for (int i = 0; i < ObsImprov::HEADER_LENGTH; i++) {
    out.push_back((uint8_t) ObsImprov::HEADER[i]);
  }
  out.insert(out.end(), payload.begin(), payload.end());

  uint8_t calculated_checksum = 0;
  for (uint8_t byte: out) {
    calculated_checksum += byte;
  }
  out.push_back(calculated_checksum);
  out.push_back(SEPARATOR);

  stream->write(out.data(), out.size());
  stream->flush();
  ESP_LOG_BUFFER_HEXDUMP(__FILE__ "->send", out.data(), out.size(), ESP_LOG_INFO);
}

bool ObsImprov::isCompleteImprovMessage(std::vector<uint8_t> buffer) const {
  if (buffer.size() <= 2) {
    return false;
  }
  if (buffer.size() < (3u + buffer[1])) {
    return false;
  }
  return true;
}

bool ObsImprov::isValidImprovMessage(std::vector<uint8_t> buffer) const {
  log_d("received message of type: 0x%02x", buffer[0]);
  int dataLength = buffer[1];
  uint8_t calculated_checksum = 0xDE; /* from header */
  for (int pos = 0; pos < dataLength + 2; pos++) {
    calculated_checksum += buffer[pos];
  }
  if (calculated_checksum == buffer[dataLength + 2]) {
    log_d("Correct checksum 0x%02x", calculated_checksum);
  } else {
    log_w("Wrong checksum 0x%02x != 0x%02x", calculated_checksum, buffer[dataLength + 2]);
  }
  return calculated_checksum == buffer[dataLength + 2];
}
