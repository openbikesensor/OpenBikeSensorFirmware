// SPDX-License-Identifier: LGPL-3.0-or-later
#include "displayUpdate.h"
#include <cassert>

int main() {
  display::DirtyTiles dirty;
  dirty.mark({1, 1, 7, 40});
  int areas = 0, frames = 0;
  auto full = [&] { ++frames; return frames > 1; };
  auto area = [&](unsigned x, unsigned row, unsigned width) {
    assert(x == 0 && row == unsigned(areas) && width == 1);
    return ++areas != 2;
  };
  assert(!display::transfer(dirty, full, area));
  assert(areas == 2 && frames == 0 && dirty.full());
  dirty.mark({80, 5, 5, 5});
  assert(!display::transfer(dirty, full, area));
  assert(dirty.full());
  assert(display::transfer(dirty, full, area));
  assert(dirty.empty());
  assert(display::transfer(dirty, full, area));
  assert(areas == 2 && frames == 2);
}
