// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "displayTiles.h"

namespace display {

// Keep the framebuffer authoritative. A failed span invalidates the entire
// controller image, even if an earlier row was already accepted.
template<class SendFull, class SendArea>
bool transfer(DirtyTiles &tiles, SendFull full, SendArea area) {
  bool ok = true;
  if (tiles.full()) {
    ok = full();
  } else {
    tiles.forEachSpan([&](unsigned x, unsigned y, unsigned width) {
      if (ok) ok = area(x, y, width);
    });
  }
  if (ok) tiles.clear();
  else tiles.markAll();
  return ok;
}

} // namespace display
