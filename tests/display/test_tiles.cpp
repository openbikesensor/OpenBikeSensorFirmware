// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayTiles.h"
#include <array>
#include <cassert>
#include <climits>
#include <vector>

using display::DirtyTiles;
using Spans = std::vector<std::array<unsigned, 3>>;

static Spans spans(const DirtyTiles &tiles) {
  Spans result;
  tiles.forEachSpan([&](unsigned first, unsigned row, unsigned count) {
    result.push_back({first, row, count});
  });
  return result;
}

int main() {
  static_assert(sizeof(DirtyTiles) == 16, "One bit per tile");
  DirtyTiles tiles;
  assert(tiles.empty());
  tiles.mark({0, 0, 0, 8});
  tiles.mark({0, 1, 8, -1});
  tiles.mark({-8, -8, 8, 8});
  tiles.mark({128, 0, 8, 8});
  tiles.mark({0, 64, 8, 8});
  tiles.mark({INT_MIN, 0, INT_MAX, 8});
  assert(tiles.empty() && spans(tiles).empty());

  tiles.mark({7, 7, 2, 2});
  assert(spans(tiles) == Spans({{0, 0, 2}, {0, 1, 2}}));
  tiles.mark({48, 0, 8, 8});
  tiles.mark({48, 0, 8, 8});
  tiles.mark({127, 63, INT_MAX, INT_MAX});
  assert(spans(tiles) == Spans({{0, 0, 7}, {0, 1, 2}, {15, 7, 1}}));
  assert(!tiles.empty() && !tiles.full());

  tiles.clear();
  tiles.mark({-2, -1, 10, 9});
  assert(spans(tiles) == Spans({{0, 0, 1}}));
  tiles.mark({0, 0, 128, 64});
  assert(tiles.full());
  tiles.clear();
  assert(tiles.empty());
  tiles.markAll();
  assert(tiles.full());
  const auto all = spans(tiles);
  assert(all.size() == 8);
  for (unsigned row = 0; row < 8; ++row) {
    assert(all[row][0] == 0 && all[row][1] == row && all[row][2] == 16);
  }
}
