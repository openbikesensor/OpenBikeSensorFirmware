// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <stdint.h>

namespace ObsSD {
bool mount();
uint8_t clockMHz();

constexpr uint32_t testBytes = 10 * 1024;
// Time to create, write and close a temporary file. Zero on any failure.
uint32_t testWriteMicros();
}
