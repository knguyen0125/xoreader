#!/bin/sh
# A chapter in ten scripts, and a book with all 19, with less and less memory. Enough: the same pages as without a
# limit. Less: pages with boxes for some scripts, never an empty chapter, never a stop.
# Then the book opens again with enough memory: all letters must come back.
#
#   tests/memory/run.sh [--no-build]        builds build/x4like first (tests/memory/build.sh)
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
F="out/font-release/card/fonts"; D="$ROOT/out/memory-check"
[ -d "$F/NotoSerifCJK" ] || { echo "   NOT TESTED: no $F. Build it once: scripts/build-font-release.py"; exit 0; }
[ "$1" = --no-build ] || tests/memory/build.sh || exit 1
rm -rf "$D"; mkdir -p "$D"; python3 -I tests/cjk/notes.py "$D/ten.epub" || exit 1
XO_BACKUP="japanese=$F/LXGWWenKai:chinese=$F/LXGWWenKai:korean=$F/NotoSerifCJK:arabic=$F/NotoNaskhArabic:other=$F/NotoSerif"
for k in Thai Khmer Devanagari Hebrew Tamil Bengali Gurmukhi Gujarati Oriya Telugu Kannada Malayalam Sinhala Lao Myanmar; do
  XO_BACKUP="$XO_BACKUP:$(echo $k | tr '[:upper:]' '[:lower:]')=$F/NotoSerif$k"
done
R="build/x4like/bin/xo-render-heap --crosspoint --cpfont $F/Bitter"
export XO_BACKUP R D
$R --out "$D/all" --cache "$D/c" "$D/ten.epub" >"$D/all.txt" 2>&1 || { echo "   memory: the book without a limit fails"; exit 1; }
# The indexes of the fonts stay. The pages go, and the letters: they must be drawn again.
find "$D/c" \( -name "[0-9]*.bin" -o -name '*.p' -o -name '*.fibp' -o -name ready.bin \) -delete
# shellcheck disable=SC2016
one='kb=$0; cp -R "$D/c" "$D/c$kb"; XO_HEAP=$kb XO_TTF_SMALL=1 $R --out "$D/$kb" --cache "$D/c$kb" "$D/ten.epub" >"$D/$kb.txt" 2>&1; r=$?
  n=$(find "$D/$kb" -name "*.png" | wc -l | tr -d " "); same=1
  for p in "$D"/all/ten/*.png; do cmp -s "$p" "$D/$kb/ten/$(basename "$p")" || same=0; done
  $R --out "$D/$kb-again" --cache "$D/c$kb" "$D/ten.epub" >"$D/$kb-again.txt" 2>&1; again=1
  for p in "$D"/all/ten/*.png; do cmp -s "$p" "$D/$kb-again/ten/$(basename "$p")" || again=0; done
  echo "$kb $r $n $same $again"; rm -rf "$D/c$kb"'
seq 85 3 134 | xargs -n1 -P4 sh -c "$one" | sort -n >"$D/result.txt"
awk -v all="$(find "$D/all" -name '*.png' | wc -l | tr -d ' ')" '
  { n++; if ($2 != 0 || $3 == 0 || $5 != 1 || ($1 >= 118 && ($4 != 1 || $3 != all))) { bad++; print "     " $1 " KB: exit " $2 ", " $3 " pages, the same: " $4 ", when it opens again: " $5 } if ($4 == 1 && least == 0) least = $1; if ($4 != 1) few++ }
  END { print "   memory: ten scripts at " n " sizes, complete from " least " KB, " few + 0 " with boxes, faults: " bad + 0; exit bad > 0 || n == 0 || few == 0 }' "$D/result.txt"
bad=$?
# All 19 scripts, a chapter for each and one with all: no stop and no empty chapter.
python3 -I tests/cjk/all.py "$D/all.epub"
$R --out "$D/s" --cache "$D/sc" "$D/all.epub" >"$D/s.txt" 2>&1 || { echo "   memory: the book with 19 scripts fails without a limit"; bad=1; }
find "$D/sc" \( -name "[0-9]*.bin" -o -name '*.p' -o -name '*.fibp' -o -name ready.bin \) -delete
# shellcheck disable=SC2016
one='kb=$0; cp -R "$D/sc" "$D/sc$kb"; XO_HEAP=$kb XO_TTF_SMALL=1 $R --no-png --out "$D/s$kb" --cache "$D/sc$kb" "$D/all.epub" >"$D/s$kb.txt" 2>&1; echo "$kb $? $(grep -oE "[0-9]+ ok" "$D/s$kb.txt")"; rm -rf "$D/sc$kb"'
seq 130 10 170 | xargs -n1 -P4 sh -c "$one" | sort -n >"$D/scripts.txt"
awk '{ n++; if ($2 != 0 || $3 != 20) { bad++; print "     " $1 " KB: exit " $2 ", " $3 + 0 " of 20 chapters" } }
  END { print "   memory: 19 scripts at " n " sizes, faults: " bad + 0; exit bad > 0 || n == 0 }' "$D/scripts.txt" || bad=1
exit $bad
