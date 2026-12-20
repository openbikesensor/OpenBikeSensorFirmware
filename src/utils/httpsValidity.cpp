#include "httpsValidity.h"

#include <cstdio>
#include <tuple>

namespace {
constexpr int lifetimeDays = 824;
constexpr int renewalDays = 30;

int monthDays(int year, int month) {
  constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  return month == 2 && leap ? 29 : days[month - 1];
}

bool valid(const HttpsUtc &t) {
  return t.year >= 1970 && t.year <= 9999 && t.month >= 1 && t.month <= 12 &&
         t.day >= 1 && t.day <= monthDays(t.year, t.month) &&
         t.hour >= 0 && t.hour < 24 && t.minute >= 0 && t.minute < 60 &&
         t.second >= 0 && t.second < 60;
}

bool earlier(const HttpsUtc &a, const HttpsUtc &b) {
  return std::tie(a.year, a.month, a.day, a.hour, a.minute, a.second) <
         std::tie(b.year, b.month, b.day, b.hour, b.minute, b.second);
}

// Do not add a multi-year interval to a signed 32-bit Unix timestamp.
HttpsUtc addDays(HttpsUtc t, int days) {
  t.day += days;
  while (t.day > monthDays(t.year, t.month)) {
    t.day -= monthDays(t.year, t.month);
    if (++t.month == 13) {
      t.month = 1;
      ++t.year;
    }
  }
  return t;
}

bool format(const HttpsUtc &t, char (&out)[15]) {
  return std::snprintf(out, sizeof(out), "%04d%02d%02d%02d%02d%02d",
                       t.year, t.month, t.day, t.hour, t.minute, t.second) == 14;
}
} // namespace

bool makeHttpsValidity(const HttpsUtc *now, int buildYear, HttpsValidity &output) {
  output = {};
  HttpsUtc start, end;
  if (now) {
    if (!valid(*now)) return false;
    start = *now;
    end = addDays(start, lifetimeDays);
    if (!valid(end)) return false;
  } else {
    if (buildYear < 1971 || buildYear > 9990) return false;
    start = {buildYear - 1, 1, 1, 0, 0, 0};
    end = {buildYear + 9, 1, 1, 0, 0, 0};
  }
  return format(start, output.notBefore) && format(end, output.notAfter);
}

HttpsValidityStatus checkHttpsValidity(const HttpsUtc *now, HttpsUtc start, HttpsUtc end) {
  using Status = HttpsValidityStatus;
  if (!valid(start) || !valid(end) || !earlier(start, end)) return Status::Invalid;
  if (!now) return Status::UnknownTime;
  if (!valid(*now)) return Status::Invalid;
  if (earlier(*now, start)) return Status::NotYetValid;
  if (earlier(end, *now)) return Status::Expired;
  return earlier(addDays(*now, renewalDays), end) ? Status::Valid : Status::RenewSoon;
}
