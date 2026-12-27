#!/bin/sh
# esp32-S3-ws4-shelly-cp v0.2.0
# Renders the README screenshots with the firmware's own UI code, on a PC (Linux or macOS, g++).
# Usage: sh tools/screenshots/build.sh    (output in tools/screenshots/out)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SKETCH=$(cd "$HERE/../.." && pwd)
WORK="$HERE/.build"
mkdir -p "$WORK/obj" "$WORK/ui" "$HERE/out"
[ -d "$WORK/lvgl" ] || git clone -q --depth 1 -b v8.4.0 https://github.com/lvgl/lvgl.git "$WORK/lvgl"
INC="-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -I$HERE/stub -I$SKETCH -I$WORK/lvgl"
if [ ! -f "$WORK/liblvgl.a" ]; then
  for f in $(find "$WORK/lvgl/src" -name '*.c'); do
    gcc -O1 -w -c $INC "$f" -o "$WORK/obj/$(echo "$f" | md5sum | cut -c1-12).o"
  done
  ar rcs "$WORK/liblvgl.a" "$WORK"/obj/*.o
fi
for f in "$SKETCH"/ui.cpp "$SKETCH"/ui_settings.cpp; do
  g++ -std=gnu++17 -O0 -Wall -Wno-unused-function $INC -c "$f" -o "$WORK/ui/$(basename "$f" .cpp).o"
done
gcc -O1 -w $INC -c "$SKETCH/font_latin1.c" -o "$WORK/ui/font_latin1.o"
gcc -O1 -w $INC -c "$SKETCH/font_icons.c" -o "$WORK/ui/font_icons.o"
g++ -std=gnu++17 -O0 -w $INC -o "$WORK/shots" "$HERE/shots.cpp" "$WORK"/ui/*.o "$WORK/liblvgl.a" -lm
rm -f "$HERE"/out/*
"$WORK/shots" "$HERE/out"
python3 "$HERE/topng.py" "$HERE/out"
echo "Screenshots in $HERE/out (sheet.png shows them all)"
