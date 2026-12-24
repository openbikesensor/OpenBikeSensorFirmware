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
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SD.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <mbedtls/md.h>

#include "utils/obsClient.h"

static const String OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME("OpenBikeSensorFlash");
static const int SHA256_HASH_LEN = 32;

bool Firmware::downloadToSd(String url, String filename, bool unsafe) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (attempt) {
      delay(500);
      const uint32_t started = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - started < 10000) delay(100);
    }

    if (!unsafe) {
      ObsClient client;
      File out = SD.open(filename, FILE_WRITE);
      if (!out) { mLastMessage = "storage"; return false; }
      const bool ok = client.download(url, mUserAgent, APP_PARTITION_SIZE,
        [&](uint8_t *data, size_t n, size_t) { return out.write(data, n) == n; });
      out.close();
      mLastMessage = client.error;
      if (ok) return true;
      if (!SD.remove(filename) || client.error == "storage" || client.error == "size") return false;
      continue;
    }
    // ESP-IDF is built without CONFIG_ESP_TLS_INSECURE. Only the explicit
    // legacy override uses Arduino. Never retry a verified transfer here.
    WiFiClientSecure client;
    client.setInsecure();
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

bool FlashAppWriter::write(const uint8_t *data, size_t count) {
  if (count > Firmware::FLASH_APP_PARTITION_SIZE - received) return false;
  if (!handle) {
    // Check the image type before erasing the existing Flash App, even when
    // the multipart parser delivers only a few bytes in its first chunk.
    size_t take = std::min(count, sizeof(header) - received);
    memcpy(header + received, data, take);
    received += take;
    if (received < sizeof(header)) return true;
    data += take;
    count -= take;
    esp_app_desc_t desc;
    memcpy(&desc, header + sizeof(header) - sizeof(desc), sizeof(desc));
    if (header[0] != ESP_IMAGE_HEADER_MAGIC || desc.magic_word != ESP_APP_DESC_MAGIC_WORD ||
        strncmp(desc.project_name, OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME.c_str(), sizeof(desc.project_name))) {
      return false;
    }
    validHeader = true;
    const auto *target = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
    if (!target || target == esp_ota_get_running_partition() ||
        esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK ||
        esp_ota_write(handle, header, sizeof(header)) != ESP_OK) return false;
  }
  received += count;
  return !count || esp_ota_write(handle, data, count) == ESP_OK;
}

bool FlashAppWriter::finish() {
  if (!handle) return false;
  esp_err_t result = esp_ota_end(handle);
  handle = 0;
  return result == ESP_OK && !Firmware::getFlashAppVersion().isEmpty();
}

bool Firmware::downloadToFlash(String url,
                               std::function<void(uint32_t pos, uint32_t size)> progress,
                               bool unsafe) {
  FlashAppWriter writer;
  auto write = [&](uint8_t *data, size_t n, size_t total) {
    if (!writer.write(data, n)) return false;
    progress(writer.written(), total ? total : FLASH_APP_PARTITION_SIZE);
    return true;
  };
  if (!unsafe) {
    ObsClient client;
    if (!client.download(url, mUserAgent, FLASH_APP_PARTITION_SIZE, write)) {
      mLastMessage = client.error;
      return false;
    }
  } else {
    // Compatibility for explicit TLS override on IDF builds without insecure TLS.
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setUserAgent(mUserAgent);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.useHTTP10(true);
    http.setTimeout(10000);
    mLastMessage = "Flash App download failed";
    if (!http.begin(client, url) || http.GET() != HTTP_CODE_OK) return false;
    int expected = http.getSize();
    if (!expected || expected > int(FLASH_APP_PARTITION_SIZE)) return false;
    auto &stream = http.getStream();
    uint8_t bytes[1024];
    while (expected < 0 || writer.written() < size_t(expected)) {
      size_t n = stream.readBytes(bytes, sizeof(bytes));
      if (!n) break;
      if (!write(bytes, n, expected > 0 ? expected : 0)) return false;
    }
    if (expected > 0 && writer.written() != size_t(expected)) return false;
  }
  if (!writer.finish()) {
    mLastMessage = "Flash App validation failed";
    return false;
  }
  return true;
}

String Firmware::getLastMessage() {
  return mLastMessage;
};

const esp_partition_t* Firmware::findEspFlashAppPartition() {
  for (const auto subtype : {ESP_PARTITION_SUBTYPE_APP_OTA_0, ESP_PARTITION_SUBTYPE_APP_OTA_1}) {
    const auto *part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, subtype, nullptr);
    esp_app_desc_t appDesc;
    if (!part || esp_ota_get_partition_description(part, &appDesc) != ESP_OK ||
        OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME != appDesc.project_name) {
      continue;
    }

    // A readable app description can survive damage to the boot image header.
    const esp_partition_pos_t position{.offset = part->address, .size = part->size};
    esp_image_metadata_t metadata{.start_addr = part->address};
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &position, &metadata) == ESP_OK) {
      return part;
    }
    log_w("Invalid Flash App image in partition %s", part->label);
  }
  return nullptr;
}

static String buildId(const esp_app_desc_t &desc) {
  const char hex[] = "0123456789abcdef";
  String id;
  id.reserve(64);
  for (uint8_t b : desc.app_elf_sha256) {
    id += hex[b >> 4];
    id += hex[b & 15];
  }
  return id;
}

String Firmware::runningBuild() {
  esp_app_desc_t desc;
  if (esp_ota_get_partition_description(esp_ota_get_running_partition(), &desc) != ESP_OK) return {};
  return buildId(desc);
}

String Firmware::getFlashAppVersion(String *build) {
  const esp_partition_t *part = findEspFlashAppPartition();
  if (!part) return {};
  esp_app_desc_t app_desc;
  esp_err_t ret = ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_get_partition_description(part, &app_desc));
  String version;
  if (ret == ESP_OK) {
    version = app_desc.version;
    if (build) *build = buildId(app_desc);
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
  esp_app_desc_t desc;
  const size_t offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  if (fileSize < offset + sizeof(desc) + SHA256_HASH_LEN || fileSize > APP_PARTITION_SIZE) {
    error = "Invalid firmware size.";
  } else if (f.read() != ESP_IMAGE_HEADER_MAGIC || !f.seek(offset) ||
             f.read(reinterpret_cast<uint8_t *>(&desc), sizeof(desc)) != sizeof(desc) ||
             desc.magic_word != ESP_APP_DESC_MAGIC_WORD || !f.seek(0)) {
    error = "Invalid ESP application.";
  } else if (!strncmp(desc.project_name, OPEN_BIKE_SENSOR_FLASH_APP_PROJECT_NAME.c_str(), sizeof(desc.project_name))) {
    error = "Use the Flash App installer for this image.";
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
