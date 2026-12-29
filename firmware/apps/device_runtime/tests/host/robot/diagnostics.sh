#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
app=$(realpath "$here/../../..")
lv=$(realpath "$app/../../../modules/lib/gui/lvgl")
out=${1:?"Pass an isolated output directory"}
mkdir -p "$out"
cmake -G Ninja -S "$lv" -B "$out/lvgl" -DCMAKE_BUILD_TYPE=Release -DLV_CONF_SKIP=ON \
  -DCMAKE_C_FLAGS=-DLV_FONT_MONTSERRAT_20=1 -DCONFIG_LV_BUILD_DEMOS=OFF \
  -DCONFIG_LV_BUILD_EXAMPLES=OFF -DLV_BUILD_INSTALL=OFF
cmake --build "$out/lvgl" -j4 --target lvgl
python3 -B "$app/../../scripts/diagnostic_layout.py" \
    "$app/profiles/board-diagnostics/diagnostics.json" "$app/assets/lcd/layout.json" "$out/diagnostics.g.h"
cc -I"$out" -std=c11 -Wall -Werror -DLV_CONF_SKIP -DLV_FONT_MONTSERRAT_20=1 -I"$lv" \
  -I"$app/include/application" "$here/diagnostics.c" "$app/src/application/diagnostic_view.c" \
  "$out/lvgl/liblvgl.a" -lm -o "$out/diagnostics"
"$out/diagnostics"
"$out/diagnostics" "$out/example.rgb565"
