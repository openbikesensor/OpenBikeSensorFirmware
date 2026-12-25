// SPDX-License-Identifier: LGPL-3.0-or-later
#include "sdCard.h"

#include <SD.h>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace ObsSD {
static uint8_t mountedMHz;

uint8_t clockMHz() {
  return mountedMHz;
}

bool mount() {
  // SD.begin() ignores the frequency once mounted. Keep the first successful clock.
  if (mountedMHz) return true;
  for (uint8_t mhz : {20, 10, 4}) {
    if (SD.begin(SS, SPI, mhz * 1000000U)) {
      mountedMHz = mhz;
      log_i("SD mounted at %u MHz", mhz);
      return true;
    }
    log_w("SD mount failed at %u MHz", mhz);
  }
  return false;
}

uint32_t testWriteMicros() {
  if (!mountedMHz) return 0;
  // Exclusive creation on Arduino SD's default VFS mount protects existing files.
  char path[32];
  snprintf(path, sizeof(path), "/sd/obs%08x.tmp", unsigned(esp_random()));
  uint8_t block[1024];
  static_assert(testBytes % sizeof(block) == 0);
  const uint32_t start = micros();
  int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return 0;
  bool ok = true;
  for (size_t i = 0; ok && i < testBytes / sizeof(block); ++i) {
    memset(block, 0xA5 ^ i, sizeof(block));
    ok = write(fd, block, sizeof(block)) == sizeof(block);
  }
  if (close(fd) != 0) ok = false;
  const uint32_t elapsed = micros() - start;

  if (ok) {
    fd = open(path, O_RDONLY);
    ok = fd >= 0;
    for (size_t i = 0; ok && i < testBytes / sizeof(block); ++i) {
      if (read(fd, block, sizeof(block)) != sizeof(block)) {
        ok = false;
        break;
      }
      for (uint8_t byte : block) {
        if (byte != (0xA5 ^ i)) ok = false;
      }
    }
    if (fd >= 0 && close(fd) != 0) ok = false;
  }
  if (unlink(path) != 0) ok = false;
  return ok ? elapsed : 0;
}
}
