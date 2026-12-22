#!/bin/sh
# Font file reads of whole-book layouts (and of drawing the first pages),
# with the X4's cache sizes.
#   scripts/count-reads.sh BOOK.epub...
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
FLAGS="$(grep -o -- '-DXO_\(SMALL_FONT_CACHE\|GLYPH_SLOTS\|KERN_SLOTS\|MAX_STYLES\)=[0-9]*' "${XO_FIRMWARE:-$HOME/Projects/xoreader-firmware}/platformio.ini" | sort -u | tr '\n' ' ')"
BUILD_NAME=xo-x4 XO_EXTRA_FLAGS="$FLAGS" "$ROOT/scripts/build.sh" >/dev/null || exit 1
T="$(mktemp -d)"
n=0
for book in "$@"; do
  n=$((n + 1))
  for pages in 0 40; do
    ( "$ROOT/build/xo-x4/bin/xo-render" --crosspoint --pages $pages --cpfont "${XO_FONT:-$ROOT/out/fonts/ND_Bitter_M_SC_CJK}" \
        --out "$T/$n-$pages" --cache "$T/c$n-$pages" "$book" 2>&1 |
      grep -o "[0-9]* file reads ([^)]*)" | sed "s/^/pages $pages: /; s|\$|  $(basename "$book" | cut -c1-40)|" >"$T/$n-$pages.txt" ) &
  done
done
wait
cat "$T"/*.txt
rm -rf "$T"
