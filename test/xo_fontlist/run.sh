#!/bin/sh
# Tests the list of the font families that each start reads (list.cpp).
set -e
cd "$(dirname "$0")/../.."
OUT="${1:-xoreader/out/font-list}"
mkdir -p "$OUT"
c++ -std=gnu++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ilib/EpdFont test/xo_fontlist/list.cpp -o "$OUT/list"
"$OUT/list" "${2:-20000}"
