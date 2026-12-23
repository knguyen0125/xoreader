#!/bin/sh
# Builds dump.cpp and writes the font in the firmware to OUT_DIR as .cpfont files.
set -e
cd "$(dirname "$0")/../.."
OUT="$1"
mkdir -p "$OUT/obj"
cc -O1 -Ilib/uzlib/src -c lib/uzlib/src/tinflate.c -o "$OUT/obj/tinflate.o"
c++ -std=gnu++20 -O1 -DXO_ENGINE=1 -Itest/xo_flash_font/stubs -Itest/font_decompressor/stubs -Ilib/EpdFont -Ilib -Ilib/InflateReader \
  -Ilib/uzlib/src -Ilib/Utf8 -Isrc -Ixoreader/engine/font -Ixoreader/engine/FreeInkBook/include \
  -Ifreeink-sdk/libs/font/FreeInkFont/include \
  test/xo_flash_font/dump.cpp lib/EpdFont/EpdFont.cpp lib/EpdFont/EpdFontFamily.cpp lib/EpdFont/FontDecompressor.cpp \
  lib/InflateReader/InflateReader.cpp lib/Utf8/Utf8.cpp "$OUT/obj/tinflate.o" -o "$OUT/obj/dump"
"$OUT/obj/dump" "$OUT"
