#!/bin/sh
# XOReader regression tests: build, CSS probe, built-in sheet check, and
# page renders compared with the references in tests/golden.
#
#   ./test.sh            # run all checks; exit 1 when a page or count changed
#   ./test.sh --update   # write new references after an intended change
#                        # (look at the changed pages first: out/test/changed/)
#
# References:
#   tests/golden/feature/*.png   every page of the SE feature book (AA off)
#   tests/golden/pages.sha256    SHA-256 of every reference render (feature
#                                book with and without AA, corpus books)
#   tests/golden/counts.tsv      chapters and pages per book
# Corpus books are not in git: tests/golden/corpus.txt lists them under
# $CORPUS (default ~/books); a missing book is skipped
# with a warning. Corpus renders use the X4 work block (--work 64) and the
# first 2 pages of each chapter.
set -e
export LC_ALL=C  # the reference lists are sorted: the same order in every session
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
cd "$ROOT"
CORPUS="${CORPUS:-$HOME/books}"
GOLD="$ROOT/tests/golden"
OUT="$ROOT/out/test"
UPDATE=0
[ "$1" = "--update" ] && UPDATE=1
FEATURE="$ROOT/build/se-features/test-author_xoreader-feature-test.epub"
fail=0

echo "== build"
scripts/build.sh >/dev/null
VARIANT=baseline scripts/build.sh >/dev/null
echo "   xo and baseline variants built"

# The memory checker finds writes outside a block, which a normal host run
# survives and the X4 does not.
echo "== memory checker (CrossPoint set-up)"
if BUILD_NAME=asan XO_EXTRA_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=address" scripts/build.sh >"$ROOT/out/asan-build.txt" 2>&1; then
  if build/asan/bin/xo-render --crosspoint --pages 3 --out out/asan --cache "out/asan/cache-$$" "$FEATURE" >out/asan.txt 2>&1 \
    && ! grep -q "ERROR: AddressSanitizer\|runtime error" out/asan.txt; then
    echo "   clean"
  else
    grep -m4 "ERROR: AddressSanitizer\|runtime error" out/asan.txt | sed 's/^/   /'
    fail=1
  fi
  rm -rf "out/asan/cache-$$"
else
  echo "   the build failed: out/asan-build.txt"
  fail=1
fi

echo "== built-in stylesheet"
scripts/gen-builtin-sheet.sh --check

echo "== CSS probe"
rm -rf "$OUT"
mkdir -p "$OUT/renders"
probe="$(build/xo/bin/se-probe --out "$OUT/probe" build/se-probe.epub | tail -1)"
echo "   $probe"
case "$probe" in *" 0 failed"*) ;; *) fail=1 ;; esac

# render NAME EPUB [xo-render options]: renders into $OUT/renders/NAME and
# writes "NAME chapters pages" to $OUT/counts/NAME. Runs in the background.
render() {
  name="$1"
  book="$2"
  shift 2
  r="$OUT/r-$name"
  line="$(build/xo/bin/xo-render "$@" --out "$r" --cache "$r/cache" "$book" 2>/dev/null | grep "chapters (")"
  src="$(find "$r" -name report.json -exec dirname {} \; | head -1)"
  mkdir -p "$OUT/renders/$name"
  cp "$src"/*.png "$OUT/renders/$name/"
  counts="$(echo "$line" | sed -E 's/.*: ([0-9]+) chapters \(([0-9]+) ok, ([0-9]+) failed\), ([0-9]+) pages.*/\1 chapters, \3 failed, \4 pages/')"
  printf '%s\t%s\n' "$name" "$counts" >"$OUT/counts/$name"
  rm -rf "$r"
}

echo "== renders"
crossbooks=""
[ -f "$FEATURE" ] || { echo "no feature book at $FEATURE (run tests/se-features/build.sh)" >&2; exit 1; }
mkdir -p "$OUT/counts"
names="feature feature-aa"
render feature "$FEATURE" &
render feature-aa "$FEATURE" --aa &
while IFS= read -r rel; do
  case "$rel" in ''|'#'*) continue ;; esac
  book="$CORPUS/$rel"
  if [ ! -f "$book" ]; then
    echo "   warning: skipped (not found): $rel"
    continue
  fi
  name="$(basename "$rel" .epub | tr -c 'A-Za-z0-9_.-\n' '_' | cut -c1-48)"
  names="$names corpus-$name"
  render "corpus-$name" "$book" --work 64 --pages 2 &
  crossbooks="$crossbooks$book
"
done <"$GOLD/corpus.txt"
wait
for name in $names; do cat "$OUT/counts/$name"; done >"$OUT/counts.tsv"
(cd "$OUT/renders" && find . -name '*.png' | sort | xargs shasum -a 256) >"$OUT/pages.sha256"
echo "   $(wc -l <"$OUT/pages.sha256" | tr -d ' ') pages rendered"

if [ "$UPDATE" = 1 ]; then
  mkdir -p "$GOLD/feature"
  rm -f "$GOLD"/feature/*.png
  cp "$OUT"/renders/feature/*.png "$GOLD/feature/"
  python3 -I scripts/png_recompress.py "$GOLD"/feature/*.png  # small, same pixels
  cp "$OUT/pages.sha256" "$GOLD/pages.sha256"
  cp "$OUT/counts.tsv" "$GOLD/counts.tsv"
  echo "== references updated in tests/golden"
  exit "$fail"
fi

echo "== compare with tests/golden"
if ! diff -q "$GOLD/counts.tsv" "$OUT/counts.tsv" >/dev/null; then
  echo "   page counts changed:"
  diff "$GOLD/counts.tsv" "$OUT/counts.tsv" | sed 's/^/     /' || true
  fail=1
fi
changed="$(diff "$GOLD/pages.sha256" "$OUT/pages.sha256" | grep '^[<>]' | awk '{print $3}' | sort -u || true)"
if [ -n "$changed" ]; then
  n="$(echo "$changed" | wc -l | tr -d ' ')"
  echo "   $n pages differ:"
  echo "$changed" | head -30 | sed 's/^/     /'
  mkdir -p "$OUT/changed"
  for p in $changed; do
    [ -f "$OUT/renders/$p" ] && cp "$OUT/renders/$p" "$OUT/changed/$(echo "$p" | tr '/' '_' | sed 's/^\._//')"
  done
  echo "   new renders of the changed pages: out/test/changed/ (feature book references: tests/golden/feature/)"
  fail=1
else
  echo "   all pages match"
fi

# The memory set-up of the CrossPoint firmware must give the same pages.
echo "== CrossPoint set-up"
rm -rf "$OUT/crosspoint.txt"
echo "$crossbooks$FEATURE" | tr '\n' '\0' | xargs -0 scripts/check-crosspoint.sh --pages 2 >"$OUT/crosspoint.txt"
if grep -v '^PASS' "$OUT/crosspoint.txt"; then
  fail=1
else
  echo "   $(wc -l <"$OUT/crosspoint.txt" | tr -d ' ') books: every page the same as in the normal set-up"
fi

if [ "$fail" = 0 ]; then
  echo "== PASS"
else
  echo "== FAIL (after an intended change: look at the pages, then ./test.sh --update)"
fi
exit "$fail"
