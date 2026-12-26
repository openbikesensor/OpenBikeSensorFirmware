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

#ifndef OPENBIKESENSORFIRMWARE_OBSIMPROV_H
#define OPENBIKESENSORFIRMWARE_OBSIMPROV_H

/* TODO:
 *  - provide short documentation (on index.html?)
 *  - refactor as lib?
 */

#include <Stream.h>
#include <string>
#include <functional>
#include <initializer_list>
#include <vector>

/**
 * Utility class to implement the improv protocol.
 * See protocol documentation at https://www.improv-wifi.com/serial/ for
 * the specification of the protocol.
 */
class ObsImprov {
  public:
    enum class State : uint8_t {
      READY = 0x02,
      PROVISIONING = 0x03,
      PROVISIONED = 0x04,
    };

    /**
     * Create a new ObsImprov instance, able to handle incoming messages.
     * All callback methods must be expected to be called from "handle()"
     * call.
     *
     * @param initWifi callback method if new wifi data was received via improv.
     *                 must return true if a connection could be established.
     * @param getDeviceUrl if the device wifi is up the url needed to reach
     *                     the device should be returned, an empty string otherwise.
     * @param hostname read with an empty argument, otherwise apply and persist
     *                 the requested name. Return the effective name or empty on failure.
     */
    ObsImprov(const std::function<bool(const std::string &ssid, const std::string &password)> &initWifi,
              const std::function<std::string()> &getDeviceUrl,
              const std::function<std::string(const std::string &)> &hostname,
              Stream* serial) :
                mSerial(serial),
                mInitWifi(initWifi),
                mDeviceUrl(getDeviceUrl),
                mHostname(hostname) { };

    static bool validHostname(const std::string &name);

    /**
     * Check for new chars on serial.
     */
    void handle();
    // Only answer read-only requests until the configuration server is running.
    void setStarting(bool starting) { mStarting = starting; }
    bool inFrame() const { return mHeaderPos == HEADER_LENGTH; }
    void processPending();

    /**
     * Consume given char as if it had been read from serial.
     * Can be used if there are several parties interested in serial data.
     * @param c the char to be consumed.
     */
    void handle(char c);

    /**
     * Store detailed device information.
     * Should be called as soon as possible after creating a ObsImprov instance.
     * Empty data is reported upstream if needed earlier.
     */
    void setDeviceInfo(const std::string & firmwareName,
                       const std::string & firmwareVersion,
                       const std::string & hardwareVariant,
                       const std::string & deviceName);

    /**
     * Returns true if any improv message was received.
     * @return true if a improv message was received at any time
     */
    bool isActive() const;

  private:
    enum class Type : uint8_t {
      CURRENT_STATE = 0x01,
      ERROR_STATE = 0x02,
      RPC_COMMAND = 0x03,
      RPC_RESULT = 0x04
    };
    enum class Command : uint8_t {
      WIFI_SETTINGS = 0x01,
      GET_CURRENT_STATE = 0x02,
      GET_DEVICE_INFO = 0x03,
      GET_WIFI_NETWORKS = 0x04,
      HOSTNAME = 0x05,
      DEVICE_NAME = 0x06,
      GET_NETWORK_STATE = 0x07
    };
    enum class Error : uint8_t {
      NONE = 0x00,
      INVALID_RPC = 0x01,
      UNKNOWN_RPC = 0x02,
      UNABLE_TO_CONNECT = 0x03,
      BAD_HOSTNAME = 0x05,
      UNKNOWN = 0xFF
    };
    enum class Offset : uint8_t {
      TYPE = 0x00,
      LENGTH = 0x01,
      RPC_COMMAND = 0x02,
      RPC_DATA_LENGTH = 0x03,
      RPC_DATA_1 = 0x04
    };
    Stream* mSerial;
    std::vector<uint8_t> mBuffer;
    uint8_t  mHeaderPos = 0;
    std::string mFirmwareName;
    std::string mFirmwareVersion;
    std::string mHardwareVariant;
    std::string mDeviceName;
    static const char *HEADER;
    static const uint8_t HEADER_LENGTH;
    const std::function<bool(const std::string & ssid, const std::string & password)> mInitWifi;
    const std::function<std::string()> mDeviceUrl;
    const std::function<std::string(const std::string &)> mHostname;
    bool mImprovActive = false;
    bool mStarting = false;
    std::vector<uint8_t> mPending;
    std::string deviceUrl() const { return mStarting ? std::string() : mDeviceUrl(); }
    void sendNetworkResult(Command cmd, const std::string &url) const;
    void sendCurrentState(State state) const;
    void sendErrorState(Error error) const;
    void sendResult(Command command, std::initializer_list<std::string> fields) const;
    void sendPayload(Stream *stream, std::vector<uint8_t> payload) const;
    bool isCompleteImprovMessage(std::vector<uint8_t> buffer) const;
    bool isValidImprovMessage(std::vector<uint8_t> buffer) const;
    void handleImprovMessage(std::vector<uint8_t> buffer);
    void handleRpcWifiSettings(std::vector<uint8_t> &buffer) const;
    void handleRpcGetCurrentState() const;
    void handleRpcGetWifiNetworks() const;
    void handleImprovBody();
};


#endif //OPENBIKESENSORFIRMWARE_OBSIMPROV_H
