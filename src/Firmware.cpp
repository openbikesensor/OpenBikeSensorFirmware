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
#include "Arduino.h"
#include "Firmware.h"
#include <algorithm>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <SD.h>
#include <Update.h>
#include <esp_ota_ops.h>

// https://docs.platformio.org/en/latest/platforms/espressif32.html#embedding-binary-data
extern const uint8_t x509_crt_bundle_start[] asm("_binary_src_truststore_x509_crt_bundle_start");

static const String OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME("OpenBikeSensorFlash");
static const size_t APP_PARTITION_SIZE = 0x380000; // read from part?
static const int SHA256_HASH_LEN = 32;

bool Firmware::downloadToSd(String url, String filename, bool unsafe) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (attempt) {
      delay(500);
      const uint32_t started = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - started < 10000) delay(100);
    }

    WiFiClientSecure client;
    if (!unsafe) client.setCACertBundle(x509_crt_bundle_start);
    else client.setInsecure();
    HTTPClient http;
    http.setUserAgent(mUserAgent);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setReuse(false);

    if (!http.begin(client, url)) return false;
    const int status = http.GET();
    log_i("Firmware download attempt %d got HTTP result %d", attempt + 1, status);
    if (status > 0 && status != HTTP_CODE_OK) return false;
    if (status == HTTP_CODE_OK) {
      const int expected = http.getSize();
      if (expected == 0 || expected > int(APP_PARTITION_SIZE)) return false;
      File newFile = SD.open(filename, FILE_WRITE);
      if (!newFile) return false;
      const int written = http.writeToStream(&newFile);
      newFile.close();
      log_i("Firmware download wrote %d bytes, expected %d", written, expected);
      if (written > 0 && (expected < 0 || written == expected)) return true;
      // Start over with a new HTTP connection and an empty staging file.
      if (!SD.remove(filename)) return false;
    }
  }
  return false;
}

bool Firmware::downloadToFlash(String url,
                               std::function<void(uint32_t pos, uint32_t size)> progress,
                               bool unsafe) {
  WiFiClientSecure client;
  if (!unsafe) client.setCACertBundle(x509_crt_bundle_start);
  else client.setInsecure();
  HTTPClient http;
  http.setUserAgent(mUserAgent);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  progress(0, 999);
  if (!http.begin(client, url) || http.GET() != HTTP_CODE_OK) {
    http.end();
    mLastMessage = "Download failed";
    return false;
  }

  const int expected = http.getSize();
  bool ok = expected != 0 && Update.begin(expected > 0 ? size_t(expected) : UPDATE_SIZE_UNKNOWN);
  if (ok) {
    Update.onProgress(progress);
    Stream &stream = http.getStream();
    byte buffer[1024];
    size_t written = 0;
    while (expected < 0 || written < size_t(expected)) {
      const size_t wanted = expected < 0 ? sizeof(buffer) : std::min(sizeof(buffer), size_t(expected) - written);
      const size_t count = stream.readBytes(buffer, wanted);
      if (!count) break;
      if (Update.write(buffer, count) != count) {
        ok = false;
        break;
      }
      written += count;
    }
    ok = ok && written && (expected < 0 || written == size_t(expected));
  }
  http.end();
  // Installing the helper must leave OBS selected for the next boot.
  if (!ok || !Update.end(expected < 0)) {
    if (Update.isRunning()) Update.abort();
    mLastMessage = Update.hasError() ? Update.errorString() : "Incomplete download";
    return false;
  }
  if (esp_ota_set_boot_partition(esp_ota_get_running_partition()) != ESP_OK) {
    mLastMessage = "Boot selection failed";
    return false;
  }
  mLastMessage = "Success";
  return true;
}

String Firmware::getLastMessage() {
  return mLastMessage;
};

const esp_partition_t* Firmware::findEspFlashAppPartition() {
  const esp_partition_t *part
    = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);

  esp_app_desc_t app_desc;
  esp_err_t ret = ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_get_partition_description(part, &app_desc));

  if (ret != ESP_OK || OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME != app_desc.project_name) {
    part
      = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1,
                                 nullptr);
    ret = ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_get_partition_description(part, &app_desc));
  }

  if (ret == ESP_OK && OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME == app_desc.project_name) {
    return part;
  } else {
    return nullptr;
  }
}

String Firmware::getFlashAppVersion() {
  const esp_partition_t *part = findEspFlashAppPartition();
  if (!part) return {};
  esp_app_desc_t app_desc;
  esp_err_t ret = ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_get_partition_description(part, &app_desc));
  String version;
  if (ret == ESP_OK) {
    version = app_desc.version;
  }
  return version;
}

static bool calculateSha256(File &f, uint8_t *shaResult, size_t remaining) {
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  bool ok = mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0) == 0 &&
            mbedtls_md_starts(&ctx) == 0;
  uint8_t buffer[1024];
  while (ok && remaining) {
    const size_t count = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
    ok = f.read(buffer, count) == count && mbedtls_md_update(&ctx, buffer, count) == 0;
    remaining -= count;
  }
  ok = ok && mbedtls_md_finish(&ctx, shaResult) == 0;
  mbedtls_md_free(&ctx);
  return ok;
}

String Firmware::checkSdFirmware(const char *filename) {
  String error;
  File f = SD.open(filename, FILE_READ);
  if (!f) {
    error = String("Failed to find '") + filename + "' on sd card.";
    return error;
  }
  const size_t fileSize = f.size();
  if (fileSize <= SHA256_HASH_LEN || fileSize > APP_PARTITION_SIZE) {
    error = "Invalid firmware size.";
  } else {
    uint8_t shaResult[SHA256_HASH_LEN];
    if (!calculateSha256(f, shaResult, fileSize - SHA256_HASH_LEN)) return "Read failed.";

    for (int i = 0; i < SHA256_HASH_LEN; i++) {
      int c = f.read();
      if (shaResult[i] != c) {
        error = "Checksum mismatch.";
        break;
      }
    }
  }
  f.close();
  return error;
}

bool Firmware::switchToFlashApp() {
  bool success = false;
  const esp_partition_t *part = findEspFlashAppPartition();
  if (part) {
    success = (ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_set_boot_partition(part)) == ESP_OK);
  }
  return success;
}
