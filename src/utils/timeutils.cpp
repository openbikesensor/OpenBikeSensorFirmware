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

#include "timeutils.h"

#include <atomic>
#include <esp_sntp.h>
#include <time.h>
#include <sys/time.h>


static constexpr int32_t GPS_UTC_OFFSET_SECONDS = 18;
static std::atomic<bool> clockSyncedByNtp{false};

const uint32_t TimeUtils::SECONDS_PER_DAY = 60L * 60 * 24;
const uint32_t TimeUtils::SECONDS_PER_WEEK = SECONDS_PER_DAY * 7;
// use difftime() ?
/* GPS Start time is 1980-01-06T00:00:00Z  */
const uint32_t TimeUtils::GPS_EPOCH_OFFSET = 315964800L;


static constexpr time_t EARLIEST_SYSTEM_TIME = 1609681614;

const time_t TimeUtils::PAST_TIME = 30 * 365 * 24 * 60 * 60;
const char *TimeUtils::WEEK_DAYS[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
const char *TimeUtils::MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };


String TimeUtils::dateTimeToString(time_t timeIn) {
  char date[32];
  time_t theTime;
  if (timeIn == 0) {
    theTime = time(nullptr);
  } else {
    theTime = timeIn;
  }
  tm timeStruct;
  gmtime_r(&theTime, &timeStruct);
  snprintf(date, sizeof(date),
           "%04d-%02d-%02dT%02d:%02d:%02d",
           timeStruct.tm_year + 1900, timeStruct.tm_mon + 1, timeStruct.tm_mday,
           timeStruct.tm_hour, timeStruct.tm_min, timeStruct.tm_sec);
  String result(date);
  if (timeIn == 0 && theTime > EARLIEST_SYSTEM_TIME) {
    result += 'Z';
  }
  return result;
}

String TimeUtils::timeToString(time_t timeIn) {
  char date[32];
  time_t theTime;
  if (timeIn == 0) {
    theTime = time(nullptr);
  } else {
    theTime = timeIn;
  }
  if (theTime == 0) {
    theTime = time(nullptr);
  }
  tm timeStruct;
  gmtime_r(&theTime, &timeStruct);
  snprintf(date, sizeof(date),
           "%02d:%02d:%02d",
           timeStruct.tm_hour, timeStruct.tm_min, timeStruct.tm_sec);
  String result(date);
  if (timeIn == 0 && theTime > EARLIEST_SYSTEM_TIME) {
    result += 'Z';
  }
  return result;
}

String TimeUtils::dateTimeToHttpHeaderString(time_t theTime) {
  char date[32];
  if (theTime == 0) {
    theTime = time(nullptr);
  }
  tm timeStruct;
  gmtime_r(&theTime, &timeStruct);
  snprintf(date, sizeof(date),
           "%s, %02d %s %04d %02d:%02d:%02d GMT",
           weekDayToString(timeStruct.tm_wday),
           timeStruct.tm_mday,
           monthToString(timeStruct.tm_mon),
           timeStruct.tm_year + 1900,
           timeStruct.tm_hour, timeStruct.tm_min, timeStruct.tm_sec);
  return String(date);
}

const char* TimeUtils::weekDayToString(uint8_t wDay) {
  if (wDay > 6) {
    return "???";
  } else {
    return WEEK_DAYS[wDay];
  }
}

const char* TimeUtils::monthToString(uint8_t mon) {
  if (mon > 11) {
    return "???";
  } else {
    return MONTHS[mon];
  }
}

void TimeUtils::setClockByNtp(const char* ntpServer) {
  if (!systemTimeIsSet()) {
    sntp_set_time_sync_notification_cb([](struct timeval *) { clockSyncedByNtp = true; });
    if (ntpServer) {
      log_d("Got additional NTP Server %s.", ntpServer);
      configTime(
        0, 0, ntpServer,
        "rustime01.rus.uni-stuttgart.de", "pool.ntp.org");
    } else {
      configTime(
        0, 0,
        "rustime01.rus.uni-stuttgart.de", "pool.ntp.org");
    }
  }
}

void TimeUtils::setClockByGps(uint32_t iTow, int32_t fTow, uint16_t week) {
  const time_t utcTime = gpsToUtc(week, iTow / 1000);
  if (clockSyncedByNtp && systemTimeIsSet()) {
    log_i("Ignore new UTC time from GPS (%s), already set via NTP (%s).",
          dateTimeToString(utcTime).c_str(),
          dateTimeToString().c_str());
    return;
  }
  // fTow is a signed fraction (ns) and might be negative, normalize so that
  // tv_usec is always in the range 0..999999.
  time_t utcSeconds = utcTime;
  int32_t microseconds = ((int32_t) (iTow % 1000) * 1000) + (fTow / 1000);
  while (microseconds < 0) {
    microseconds += 1000000;
    utcSeconds--;
  }
  while (microseconds >= 1000000) {
    microseconds -= 1000000;
    utcSeconds++;
  }
  const struct timeval now = {
    .tv_sec = utcSeconds,
    .tv_usec = microseconds
  };
  if (settimeofday(&now, nullptr) != 0) {
    log_w("Could not set UTC time from GPS.");
  }
}

void TimeUtils::setClockByNtpAndWait(const char* ntpServer, uint32_t timeoutMs) {
  setClockByNtp(ntpServer);

  log_i("Waiting %dms for NTP time sync. ", timeoutMs);
  const uint32_t startMs = millis();
  const uint32_t endMs = startMs + timeoutMs;
  while (!systemTimeIsSet() && (millis() < endMs)) {
    delay(100);
  }
  if (systemTimeIsSet()) {
    log_i("System time is set after %ums via NTP to %s.", millis() - startMs, dateTimeToString().c_str());
  } else {
    log_e("System time could not be set via NTP after %ums starting with %s.", millis() - startMs, dateTimeToString().c_str());
  }
}

bool TimeUtils::systemTimeIsSet() {
  time_t now = time(nullptr);
  log_v("time %s.", dateTimeToString(now).c_str());
  return now > EARLIEST_SYSTEM_TIME;
}

time_t TimeUtils::gpsToUtc(uint16_t week, uint32_t secondsOfWeek) {
  return static_cast<time_t>(GPS_EPOCH_OFFSET + static_cast<int64_t>(SECONDS_PER_WEEK) * week
                             + secondsOfWeek - GPS_UTC_OFFSET_SECONDS);
}

bool TimeUtils::systemTimeToGpsWeek(uint16_t &week, uint32_t &towMs) {
  const time_t now = time(nullptr);
  if (now <= EARLIEST_SYSTEM_TIME) {
    return false;
  }

  const int64_t gpsSeconds = static_cast<int64_t>(now) - GPS_EPOCH_OFFSET
      + GPS_UTC_OFFSET_SECONDS;
  const int64_t gpsWeek = gpsSeconds / SECONDS_PER_WEEK;
  if (gpsWeek > UINT16_MAX) {
    return false;
  }
  week = static_cast<uint16_t>(gpsWeek);
  towMs = static_cast<uint32_t>(gpsSeconds % SECONDS_PER_WEEK) * 1000;
  return true;
}
