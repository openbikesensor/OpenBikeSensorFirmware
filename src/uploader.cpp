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

#include "uploader.h"
#include <ArduinoJson.h>

#include "globals.h"
#include "utils/multipart.h"
#include "utils/timeutils.h"
#include "writer.h"

#include "utils/obsClient.h"

Uploader::Uploader(String portalUrl, String userToken) :
    mPortalUrl(std::move(portalUrl)),
    mPortalUserToken(std::move(userToken)) {
  TimeUtils::setClockByNtpAndWait();
}

/* Upload file as track data to "The Portal" as multipart form data.
 */
bool Uploader::upload(const String& fileName) {
  bool success = false;
  if(fileName.substring(0,7) != "/sensor"
      && !fileName.endsWith(CSVFileWriter::EXTENSION)) {
    log_e("Not sending %s wrong extension.", fileName.c_str());
    mLastStatusMessage = "Not sending " + fileName + " wrong extension.";
  } else {
    log_d("Sending '%s'.", fileName.c_str());
    File csvFile = SD.open(fileName.c_str(), "r");
    if (csvFile) {
      success = uploadFile(csvFile);
      csvFile.close();
    } else {
      log_e("file %s not found", fileName.c_str());
      mLastStatusMessage = "File " + fileName + " not found!";
    }
  }
  return success;
}

bool Uploader::uploadFile(File &file) {
  mLastLocation.clear();
  const String fileName = file.name();
  if (fileName.indexOf('"') >= 0 || fileName.indexOf('\r') >= 0 ||
      fileName.indexOf('\n') >= 0 || mPortalUserToken.indexOf('\r') >= 0 ||
      mPortalUserToken.indexOf('\n') >= 0) return false;
  MultipartStream mp;
  MultipartDataString title("title", "AutoUpload " + ObsUtils::stripCsvFileName(fileName));
  MultipartDataString description("description", "Uploaded with OpenBikeSensor " + String(OBSVersion));
  MultipartDataStream data("body", fileName, &file, "text/csv");
  mp.add(title);
  mp.add(description);
  mp.add(data);
  mp.last();
  ObsClient client;
  size_t remaining = mp.predictSize();
  if (remaining > INT_MAX || !client.open(mPortalUrl + "/api/tracks", String("OBS/") + OBSVersion,
      30000, remaining, "OBSUserId " + mPortalUserToken, mp.contentType())) {
    mLastStatusMessage = client.error;
    return false;
  }
  char buffer[1024];
  while (remaining) {
    size_t n = mp.readBytes(buffer, std::min(sizeof(buffer), remaining));
    if (!n || !client.write(buffer, n)) {
      mLastStatusMessage = "incomplete";
      return false;
    }
    remaining -= n;
    obsDisplay->drawProgressBar(5, mp.predictSize() - remaining, mp.predictSize());
  }
  if (!client.headers()) {
    mLastStatusMessage = client.error;
    return false;
  }
  mLastStatusMessage = "HTTP " + String(client.status);
  mLastLocation = client.location;
  if (mLastLocation.startsWith("/")) mLastLocation = mPortalUrl + mLastLocation;
  if (client.status != 200 && client.status != 201) return false;
  // Current portals return track.slug in JSON instead of a Location header.
  // A missing link must never turn an accepted upload into a retry.
  if (mLastLocation.isEmpty()) {
    JsonDocument filter, result;
    filter["track"]["slug"] = true;
    String body;
    char chunk[512];
    while (body.length() < 4096) {
      const int n = esp_http_client_read(client.handle, chunk, sizeof(chunk));
      if (n <= 0 || !body.concat(chunk, n)) break;
    }
    if (!deserializeJson(result, body, DeserializationOption::Filter(filter))) {
      String slug = result["track"]["slug"] | "";
      if (slug.length() && slug.length() <= 128 &&
          strspn(slug.c_str(), "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == slug.length())
        mLastLocation = mPortalUrl + "/tracks/" + slug;
    }
  }
  return true;
}

String Uploader::getLastStatusMessage() const {
  return mLastStatusMessage;
}

String Uploader::getLastLocation() const {
  return mLastLocation;
}
