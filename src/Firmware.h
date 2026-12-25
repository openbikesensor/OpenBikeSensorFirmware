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
#ifndef OPENBIKESENSORFIRMWARE_FIRMWARE_H
#define OPENBIKESENSORFIRMWARE_FIRMWARE_H


#include <functional>
#include "utils/obsClient.h"
#include <esp_ota_ops.h>
#include <esp_app_format.h>

// Writing the helper must never select it for boot. Only a verified staged
// firmware update is allowed to switch partitions.
class FlashAppWriter {
public:
  FlashAppWriter() = default;
  FlashAppWriter(const FlashAppWriter &) = delete;
  ~FlashAppWriter() { if (handle) esp_ota_abort(handle); }
  bool write(const uint8_t *data, size_t count);
  bool finish();
  bool acceptedHeader() const { return validHeader; }
  size_t written() const { return received; }
private:
  esp_ota_handle_t handle = 0;
  bool validHeader = false;
  size_t received = 0;
  uint8_t header[sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t)];
};

class Firmware {
  public:
    // Released OTA partition sizes from sd-partition-table.csv.
    static constexpr size_t APP_PARTITION_SIZE = 0x380000;
    static constexpr size_t FLASH_APP_PARTITION_SIZE = 0x40000;
    explicit Firmware(String userAgent) : mUserAgent(userAgent) {};
    bool downloadToSd(String url, String filename, bool unsafe);
    bool downloadToFlash(String url, std::function<void(uint32_t, uint32_t)> progress, bool unsafe);
    String getLastMessage();

    static String getFlashAppVersion(String *build = nullptr);
    static String runningBuild();
    static String checkSdFirmware(const char *filename);
    static bool switchToFlashApp();

  private:
    bool download(const String &url, bool unsafe, size_t limit, const ObsClient::Sink &sink);
    bool downloadWithTlsOverride(const String &url, size_t limit, const ObsClient::Sink &sink);
    String mLastMessage;
    String mUserAgent;
    static const esp_partition_t *findEspFlashAppPartition();
};


#endif //OPENBIKESENSORFIRMWARE_FIRMWARE_H
