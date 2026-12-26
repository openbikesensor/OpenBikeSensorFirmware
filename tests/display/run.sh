#!/usr/bin/env bash
# Run from the repository root with the PlatformIO obs dependencies installed.
set -eu
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
flags=(-std=c++17 -Wall -Wextra -Werror -pedantic -fsanitize=undefined -fno-sanitize-recover=undefined -Isrc)
for test in tiles recovery update; do
  c++ "${flags[@]}" tests/display/test_"$test".cpp -o "$build/$test"
  "$build/$test"
done

lib="$PWD/.pio/libdeps/obs/U8g2/src"
(
  cd "$build"
  cc -ffunction-sections -fdata-sections -c "$lib"/clib/{u8g2_{bitmap,box,fonts,buffer,d_memory,d_setup,font,hvline,intersection,ll_hvline,setup},u8x8_{8x8,byte,cad,d_ssd1306_128x64_noname,display,gpio,setup}}.c
)
c++ "${flags[@]}" -isystem "$lib" -DPROGMEM= -Wl,--gc-sections \
  tests/display/test_measurement.cpp src/displayMeasurement.cpp "$build"/*.o -o "$build/measurement"
if [[ $# -gt 0 ]]; then mkdir -p "$1"; fi
"$build/measurement" "$@"
