#!/bin/sh
# Chinese and Japanese: the regions, the marks beside words, vertical lines.
#
#   tests/cjk/run.sh [--update] [BIN]      BIN: build/xo/bin
#
# Needs a Noto CJK font in out/font-release (scripts/build-font-release.py). The pages
# of the test books must be as in tests/golden/cjk.sha256; --update writes it again.
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
update=""; [ "$1" = "--update" ] && { update=1; shift; }
B="${1:-build/xo/bin}"; F="out/font-release/card/fonts/NotoSerifCJK"; D="$ROOT/out/cjk-check"
[ -d "$F" ] || { echo "   NOT TESTED: no $F. Build it once: scripts/build-font-release.py"; exit 0; }
rm -rf "$D"; mkdir -p "$D"; bad=0
python3 -I tests/cjk/make.py "$D/books" || exit 1
[ -f out/test/css21.epub ] || { mkdir -p out/test; python3 -I tests/css21/make.py out/test/css21.epub; }
# A difficult book, as a Japanese one with vertical lines.
python3 -I tests/cjk/turn.py out/test/css21.epub "$D/books/turned.epub" ja
one() { # name, --vertical
  b="$D/books/$1.epub"; o="$D/$1"; v=""; [ -z "$2" ] || v="--vertical $2"
  XO_TTF_SMALL=1 "$B/xo-render" $v --aa --check-x4-planes --crosspoint --interrupt 5 --size 14 --cpfont "$F" --out "$o/r" --cache "$o/c" "$b" >"$o.txt" 2>&1 || echo "   $1: xo-render failed"
  # Letters that overlap give other gray pixels: only in the difficult book.
  [ "$1" = turned ] || grep -E '[1-9][0-9]* pixels differ' "$o.txt" | sed "s/^/   $1:/"
  "$B/xo-panel" $v --cpfont "$F" --out "$o/p" --places "$b" 2>/dev/null | python3 -I tests/places.py "$b" | tail -1 >"$o.places"
  grep -q ', 0 wrong' "$o.places" || echo "   $1: $(cat "$o.places")"
  # U+2044 is not in the font.
  "$B/xo-check" $v --size 14 --cpfont "$F" --out "$o/k" "$b" 2>/dev/null | grep '^F' | grep -v 'missing.*U+2044' | grep -v '^F edge 19 0' | cut -c1-140 | sed "s/^/   $1: /"
}
for n in ja zh-Hans zh-Hant zh-Hant-HK ja-v zh-Hans-v zh-Hant-v zh-Hant-HK-v; do one $n "" >"$D/$n.faults" & done
one turned 1 >"$D/turned.faults" &
wait
for f in "$D"/*.faults; do [ ! -s "$f" ] || { cat "$f"; bad=1; }; done
(cd "$D" && find . -path './*/r/*' -name '*.png' | LC_ALL=C sort | while IFS= read -r p; do shasum -a 256 "$p"; done) >"$D/pages.sha256"
if [ -n "$update" ]; then cp "$D/pages.sha256" tests/golden/cjk.sha256
elif ! cmp -s "$D/pages.sha256" tests/golden/cjk.sha256; then
  echo "   $(diff "$D/pages.sha256" tests/golden/cjk.sha256 | grep -c '^<') pages are not as before: look at out/cjk-check, then tests/cjk/run.sh --update"; bad=1
fi
echo "   $(wc -l <"$D/pages.sha256" | tr -d ' ') pages in 9 books, words: $(cat "$D"/*.places | grep -oE '[0-9]+ words' | awk '{n+=$1} END{print n}'), faults: $bad"
exit $bad
