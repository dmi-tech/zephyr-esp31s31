#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
app=$(realpath "$here/../../..")
lv=$(realpath "$app/../../../modules/lib/gui/lvgl")
out=${1:-$(mktemp -d)}
mkdir -p "$out"
out=$(realpath "$out")
python3 -B "$app/../../scripts/robot_lcd.py" "${LCD_STYLE:-$app/assets/lcd/layout.json}" "$out/lcd_style.h"
cmake -G Ninja -S "$lv" -B "$out/lvgl" -DCMAKE_BUILD_TYPE=Release -DLV_CONF_SKIP=ON \
  -DCONFIG_LV_BUILD_DEMOS=OFF -DCONFIG_LV_BUILD_EXAMPLES=OFF -DLV_BUILD_INSTALL=OFF
cmake --build "$out/lvgl" -j6 --target lvgl
xz -dc "$app/assets/lcd/lcd_atlas.h.xz" > "$out/lcd_atlas.h"
cc -std=c11 -O2 -DLV_CONF_SKIP -DLV_LVGL_H_INCLUDE_SIMPLE -I"$lv" -I"$out" \
   -I"$app/include/hardware" -I"$app/include/face/lcd" "$here/lcd.c" \
   "$app"/src/face/lcd/{behavior,face_lvgl,subtitles}.c "$out/lvgl/liblvgl.a" -lm -o "$out/lcd"
for panel in 160x80 480x320 480x272; do
  mkdir -p "$out/$panel"
  (cd "$out/$panel" && "$out/lcd" "${panel%x*}" "${panel#*x}")
done
mkdir -p "$out/st7796s"
(cd "$out/st7796s" && "$out/lcd" 480 320 --panel)
cmp "$out/480x320/poses.rgb565" "$out/st7796s/poses.rgb565"
