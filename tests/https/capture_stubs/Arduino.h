#pragma once
#include <algorithm>
#include <Print.h>

static uint32_t nowMs;
inline uint32_t millis() { return nowMs; }
static struct {
  size_t freeBytes = 50000;
  size_t getFreeHeap() const { return freeBytes; }
} ESP;
