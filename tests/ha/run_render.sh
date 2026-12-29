#!/bin/sh
# Native test of the Home Assistant screens on the panel (test_ha_render.cpp):
# drawn in bands they are the same picture as drawn directly, written once per
# pixel, and a message that changes nothing does not repaint. Needs ArduinoJson
# and the graphics library from a firmware build's libdeps.
#   LIBDEPS  the folder with both (default: the C2 SDC2 build's)
#   OUT      the test binary (its arguments: see the test); HA_SRC: the folder of the sources under test
set -eu
cd "$(dirname "$0")/../.."
LIBDEPS=${LIBDEPS:-.pio/libdeps/smalltv_c2_sdc2}
GFX="$LIBDEPS/GFX Library for Arduino/src"
HA_SRC=${HA_SRC:-src/features/ha}
OUT=${OUT:-/tmp/smalltv-ha-render-tests}
OBJ=$(mktemp -d)
trap 'rm -rf "$OBJ"' EXIT
PIDS=
build() {   # build <object> <flags and source>, in the background
  o=$1; shift
  c++ -std=gnu++17 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -DSMALLTV_ESP32C2 -DSMALLTV_C2_SDC2 -DARDUINOJSON_USE_DOUBLE=0 -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 \
    -include tests/ha/render_shim/core.h \
    -Itests/ha/render_shim -Itests/ha/shim -Itests/fuzz/shim -I"$HA_SRC" -Isrc -Isrc/features/theme \
    -isystem "$LIBDEPS/ArduinoJson/src" -I"$GFX" "$@" -c -o "$OBJ/$o.o" &
  PIDS="$PIDS $!"
}
# The library: its warnings are not ours to fix, and its circle code shifts
# negative numbers left, which GCC defines.
for f in Arduino_G Arduino_GFX Arduino_TFT Arduino_DataBus display/Arduino_ST7789; do
  build "$(basename $f)" -w -fno-sanitize=shift "$GFX/$f.cpp"
done
# maybe-uninitialized: a false alarm in ArduinoJson that the sanitizers bring out.
for f in HaMode HaIcons HaScreens; do
  build $f -Wall -Wextra -Werror -Wno-unused-parameter -Wno-maybe-uninitialized "$HA_SRC/$f.cpp"
done
for f in Gfx SunTimes Utf8Font; do build $f -Wall -Wno-unused-function "src/$f.cpp"; done
build test -Wall -Wextra -Wno-unused-parameter tests/ha/test_ha_render.cpp
for p in $PIDS; do wait "$p"; done
c++ -fsanitize=address,undefined -Wl,--wrap=malloc "$OBJ"/*.o -lm -o "$OUT"
if [ $# -gt 0 ]; then "$OUT" "$@"; exit; fi
PIDS=
for i in 0 1 2 3; do "$OUT" --part $i 4 & PIDS="$PIDS $!"; done
for p in $PIDS; do wait "$p"; done
