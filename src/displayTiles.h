// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <stdint.h>

namespace display {

struct Rect {
  int x, y, width, height;

  Rect clipped() const {
    const int left = std::max<int>(0, x);
    const int top = std::max<int>(0, y);
    // Widen before adding so even off-screen endpoints cannot overflow.
    const auto right = std::min<int64_t>(128, int64_t(x) + width);
    const auto bottom = std::min<int64_t>(64, int64_t(y) + height);
    if (right <= left || bottom <= top) return {};
    return {left, top, int(right - left), int(bottom - top)};
  }
};

struct DirtyTiles {
  void mark(Rect bounds) {
    const Rect r = bounds.clipped();
    if (!r.width) return;
    const int first = r.x / 8;
    const int last = (r.x + r.width - 1) / 8;
    const auto mask = uint16_t((1u << (last + 1)) - (1u << first));
    for (int row = r.y / 8; row <= (r.y + r.height - 1) / 8; ++row) {
      rows[row] |= mask;
    }
  }

  void markAll() {
    for (auto &row : rows) row = UINT16_MAX;
  }

  void clear() {
    for (auto &row : rows) row = 0;
  }

  bool empty() const {
    for (auto row : rows) if (row) return false;
    return true;
  }

  bool full() const {
    for (auto row : rows) if (row != UINT16_MAX) return false;
    return true;
  }

  // Emit one contiguous span per dirty row. The caller clears after success.
  template<typename Callback>
  void forEachSpan(Callback callback) const {
    for (unsigned row = 0; row < 8; ++row) {
      const auto mask = rows[row];
      if (!mask) continue;
      unsigned first = 0, last = 15;
      while (!(mask & (1u << first))) ++first;
      while (!(mask & (1u << last))) --last;
      callback(first, row, last - first + 1);
    }
  }

 private:
  uint16_t rows[8]{};
};

} // namespace display
