#include "httpsValidity.h"

#include <cassert>
#include <cstring>

using Status = HttpsValidityStatus;

static void expectWindow(const HttpsUtc &now, const char *start, const char *end) {
  HttpsValidity window{};
  assert(makeHttpsValidity(&now, 0, window));
  assert(std::strcmp(window.notBefore, start) == 0);
  assert(std::strcmp(window.notAfter, end) == 0);
}

static void testIssuance() {
  expectWindow({2030, 12, 31, 23, 59, 59}, "20301231235959", "20330403235959");
  expectWindow({2036, 2, 29, 1, 2, 3}, "20360229010203", "20380602010203");
  expectWindow({2037, 12, 31, 0, 0, 0}, "20371231000000", "20400403000000");
  expectWindow({2048, 1, 1, 0, 0, 0}, "20480101000000", "20500404000000");
  expectWindow({2099, 12, 31, 0, 0, 0}, "20991231000000", "21020404000000");

  HttpsValidity window{};
  assert(makeHttpsValidity(nullptr, 2032, window));
  assert(std::strcmp(window.notBefore, "20310101000000") == 0);
  assert(std::strcmp(window.notAfter, "20410101000000") == 0);
  assert(!makeHttpsValidity(nullptr, 0, window));
  assert(!window.notBefore[0] && !window.notAfter[0]);
  assert(!makeHttpsValidity(nullptr, 9991, window));

  const HttpsUtc invalid[] = {
      {2100, 2, 29, 0, 0, 0}, {2031, 0, 1, 0, 0, 0}, {2031, 13, 1, 0, 0, 0},
      {2031, 4, 31, 0, 0, 0}, {2031, 1, 1, 24, 0, 0}, {2031, 1, 1, 0, 60, 0},
      {2031, 1, 1, 0, 0, 60}, {9999, 1, 1, 0, 0, 0},
  };
  for (const auto &date : invalid) assert(!makeHttpsValidity(&date, 2031, window));
}

static void testClockCorrections() {
  const HttpsUtc start{2031, 1, 1, 0, 0, 0};
  const HttpsUtc end{2041, 1, 1, 0, 0, 0};
  const HttpsUtc early{2030, 12, 31, 23, 59, 59};
  const HttpsUtc late{2041, 1, 1, 0, 0, 1};
  const HttpsUtc beforeWarning{2040, 12, 1, 23, 59, 59};
  const HttpsUtc warning{2040, 12, 2, 0, 0, 0};
  assert(checkHttpsValidity(nullptr, start, end) == Status::UnknownTime);
  assert(checkHttpsValidity(&start, start, end) == Status::Valid);
  assert(checkHttpsValidity(&late, start, end) == Status::Expired);
  assert(checkHttpsValidity(&early, start, end) == Status::NotYetValid);
  assert(checkHttpsValidity(&beforeWarning, start, end) == Status::Valid);
  assert(checkHttpsValidity(&warning, start, end) == Status::RenewSoon);
  assert(checkHttpsValidity(&end, start, end) == Status::RenewSoon);
  assert(checkHttpsValidity(nullptr, end, start) == Status::Invalid);
  assert(checkHttpsValidity(nullptr, start, start) == Status::Invalid);
  const HttpsUtc bad{2031, 2, 29, 0, 0, 0};
  assert(checkHttpsValidity(&bad, start, end) == Status::Invalid);
  assert(checkHttpsValidity(nullptr, bad, end) == Status::Invalid);
}

int main() {
  testIssuance();
  testClockCorrections();
}
