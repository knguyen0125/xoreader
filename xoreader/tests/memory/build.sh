#!/bin/sh
# xo-render with the settings and the heap of the X4: build/x4like/bin/xo-render-heap.
# A pointer has 8 bytes here and 4 on the X4, so the same book needs more here.
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
FLAGS="$(sed -n '/^\[env:xoreader\]/,/^\[/p' ../platformio.ini | grep -oE '\-DXO_(SMALL_FONT_CACHE|GLYPH_SLOTS|KERN_SLOTS|MAX_STYLES)=[0-9]+' | tr '\n' ' ')"
[ -n "$FLAGS" ] || { echo "no settings of the X4 in platformio.ini"; exit 1; }
BUILD_NAME=x4like XO_EXTRA_FLAGS="$FLAGS" scripts/build.sh >/dev/null || exit 1
# shellcheck disable=SC2086
c++ -std=c++17 -O2 $FLAGS -DFREEINK_BOOK_SMALL=1 -Iengine/FreeInkBook/include -I../freeink-sdk/libs/font/FreeInkFont/include -Iengine/font \
  -Iengine/shaper -Iengine/ttf -Isim/core sim/headless/xo_render.cpp tests/memory/heap.cpp $(ls build/x4like/obj/*.o | grep -v 'xo_') -o build/x4like/bin/xo-render-heap
