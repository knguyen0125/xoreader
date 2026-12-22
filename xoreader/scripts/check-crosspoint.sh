#!/bin/sh
# Renders books in the normal set-up and in the CrossPoint set-up
# (xo-render --crosspoint: the memory blocks of the CrossPoint firmware) and
# compares every page. The pages must be the same, pixel for pixel.
#
#   scripts/check-crosspoint.sh [--pages N] BOOK.epub...
#
# XO_LENT=48000 uses the X4 lent block size (layout needs more on a 64-bit
# host than on the X4; unzip and image decode need the same).
# XO_INTERRUPT=N: the CrossPoint set-up prepares each chapter in pieces, with
# random stops (xo-render --interrupt N).
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
PAGES=12
[ "$1" = "--pages" ] && { PAGES="$2"; shift 2; }
BIN="$ROOT/build/xo/bin/xo-render"
OUT="$ROOT/out/crosspoint-check${XO_INTERRUPT:+-interrupt$XO_INTERRUPT}"  # its own folder: runs can overlap
mkdir -p "$OUT"
one() {
  book="$1"
  id="$(basename "$book" .epub | tr -c 'A-Za-z0-9_-\n' '_' | cut -c1-40)"
  rm -rf "$OUT/$id"
  mkdir -p "$OUT/$id"
  "$BIN" --work 64 --pages "$PAGES" --out "$OUT/$id/n" --cache "$OUT/$id/nc" "$book" >"$OUT/$id/n.txt" 2>&1 &
  "$BIN" --crosspoint ${XO_INTERRUPT:+--interrupt "$XO_INTERRUPT"} --pages "$PAGES" --out "$OUT/$id/c" --cache "$OUT/$id/cc" "$book" >"$OUT/$id/c.txt" 2>&1 &
  wait
  total=0; differ=0; list=""
  for f in "$OUT/$id"/n/*/*.png; do
    total=$((total + 1))
    g="$(echo "$f" | sed "s|/$id/n/|/$id/c/|")"
    cmp -s "$f" "$g" || { differ=$((differ + 1)); list="$list $(basename "$f" .png)"; }
  done
  a="$(grep -o '[0-9]* chapters ([0-9]* ok, [0-9]* failed), [0-9]* pages' "$OUT/$id/n.txt")"
  b="$(grep -o '[0-9]* chapters ([0-9]* ok, [0-9]* failed), [0-9]* pages' "$OUT/$id/c.txt")"
  [ "$a" = "$b" ] && [ "$differ" = 0 ] && grep -q '1-bit frames: 0 pixels' "$OUT/$id/c.txt" && ! grep -q 'early pages: [1-9]\|is not prepared' "$OUT/$id/c.txt" && r=PASS || r=FAIL
  echo "$r $id: $total pages compared, $differ differ$(echo "$list" | cut -c1-120); normal: $a; crosspoint: $b;$(grep 'crosspoint:' "$OUT/$id/c.txt" | sed 's/.*crosspoint://')"
}
for b in "$@"; do one "$b" & done
wait
