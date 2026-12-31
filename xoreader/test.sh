#!/bin/sh
# XOReader tests. The quick loop is for each commit, the full suite for the end
# of work on the engine and before a push.
#
#   ./test.sh              # quick: only the groups that the changed files need
#   ./test.sh GROUP...     # these groups: engine, fonts, library, card, stress
#   ./test.sh --full       # all groups
#   ./test.sh --update     # write new references after an intended change
#                          # (look at the changed pages first: out/test/changed/)
#   ./test.sh --groups FILE...   # only says which groups these files need
#
# Groups:
#   engine    build, CSS, pages compared with the references, places of words,
#             notes, the memory set-up of the X4
#   fonts     the font builder, and the font in the firmware
#   library   authors, series, corrections, progress, the next book; updates
#   card      the repairs of the SD card library, font files in one piece
#   stress    random and damaged books, the memory checker, random stops,
#             pictures against Pillow, other programs for the scripts (with "engine")
#
# Changed files: against the last commit, or the last commit itself when nothing
# is changed. A file that no rule knows needs "engine".
#
# References:
#   tests/golden/feature/*.png   every page of the SE feature book (AA off)
#   tests/golden/pages.sha256    SHA-256 of every reference render (feature
#                                book with and without AA and with other text
#                                settings, corpus books)
#   tests/golden/counts.tsv      chapters and pages per book
#   tests/golden/fonts.sha256    the font files that fonts/build.sh makes
# Corpus books are not in git, and neither are their names: each tester has a
# list in tests/golden/corpus.local.txt (see corpus.txt). Without it, only the
# books of this repository are tested. Corpus renders use the X4 work block
# (--work 64) and the first 2 pages of each chapter.
set -e
export LC_ALL=C  # the reference lists are sorted: the same order in every session
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
cd "$ROOT"
GOLD="$ROOT/tests/golden"
OUT="$ROOT/out/test"
UPDATE=0
START="$(date +%s)"

# The groups for one file, from the folder of the repository.
groups_of() {
  case "$1" in
    *.md | docs/* | xoreader/decisions/* | xoreader/scripts/x4-* | xoreader/scripts/stage-x4-sd.sh | .claude/* | .github/*) ;;
    test/xo_flash_blobs/* | lib/EpdFont/FlashBlobCache.* | test/xo_fontlist/* | lib/EpdFont/XoFontList.h) echo card ;;
    xoreader/fonts/* | xoreader/scripts/build-builtin-font.sh | lib/EpdFont/*) echo fonts ;;
    xoreader/engine/font/*) echo engine fonts ;;
    lib/XoLibrary/* | lib/LibraryIndex/* | test/xo_library/* | test/library_builder/* | test/xo_release/* | src/network/XoRelease.h | test/xo_select/* | src/activities/reader/XoSelect.h) echo library ;;
    lib/Utf8/* | lib/expat/*) echo library fonts ;;
    scripts/sdfat_patches/* | scripts/patch_sdfat.py | test/xo_sdfat/* | src/activities/reader/XoOnePiece.h) echo card ;;
    lib/OtShaper/* | freeink-sdk | freeink-sdk/*) echo engine ;;
    # The rest of the firmware has no test here: build it.
    src/* | lib/* | test/* | scripts/* | platformio.ini) ;;
    *) echo engine ;;
  esac
}
groups_for() { while IFS= read -r f; do [ -z "$f" ] || groups_of "$f"; done | tr ' ' '\n' | sort -u | tr '\n' ' '; }

ALL="engine fonts library card stress"
WHY=""
BUILD_TOO=""
case "${1:-}" in
  --update) UPDATE=1; GROUPS_ON="engine fonts" ;;
  --full) GROUPS_ON="$ALL" ;;
  --groups) shift; printf '%s\n' "$@" | groups_for; echo; exit 0 ;;
  "")
    changed_files="$(cd "$ROOT/.." && { git diff --name-only HEAD; git ls-files --others --exclude-standard; })"
    WHY="changed files"
    [ -n "$changed_files" ] || { changed_files="$(cd "$ROOT/.." && git diff --name-only HEAD~1 HEAD)"; WHY="files of the last commit"; }
    GROUPS_ON="$(echo "$changed_files" | groups_for)"
    ! echo "$changed_files" | grep -q '^src/\|^lib/\|^platformio' || BUILD_TOO=1
    WHY="$(echo "$changed_files" | wc -l | tr -d ' ') $WHY"
    ;;
  *)
    for g in "$@"; do
      case " $ALL " in *" $g "*) ;; *) echo "no group \"$g\": $ALL" >&2; exit 2 ;; esac
    done
    GROUPS_ON="$*"
    ;;
esac
on() { case " $GROUPS_ON " in *" $1 "*) return 0 ;; esac; return 1; }
if on stress && ! on engine; then GROUPS_ON="engine $GROUPS_ON"; fi  # it uses its programs and books
echo "groups: ${GROUPS_ON:-none}${WHY:+ ($WHY)}"

# The engine that passed the full suite: its files as one number.
PASSED="$ROOT/out/full-passed.txt"
ENGINE_NOW="$(find engine sim -type f -print0 | sort -z | xargs -0 shasum | shasum | cut -c1-40)"
FEATURE="$ROOT/build/se-features/test-author_xoreader-feature-test.epub"
fail=0

if on engine; then
echo "== build"
mkdir -p "$ROOT/out"
scripts/build.sh >/dev/null
echo "   built"

# XOReader must be able to leave CrossPoint: the engine and the reader core
# include no header of the firmware (src/ and lib/ of this repository).
echo "== border to CrossPoint"
git -C "$ROOT/.." ls-files src lib | grep '\.h$' | sed 's|.*/||' | sort -u >"$ROOT/out/firmware-headers.txt"
find engine sim -name '*.h' | sed 's|.*/||' | sort -u >"$ROOT/out/own-headers.txt"
used="$(grep -rhoE '^ *# *include *[<"][^>"]+' engine/FreeInkBook/include engine/FreeInkBook/src engine/font sim | sed -E 's|.*[<"]||; s|.*/||' | sort -u |
  comm -12 - "$ROOT/out/firmware-headers.txt" | comm -23 - "$ROOT/out/own-headers.txt")"
if [ -n "$used" ]; then
  echo "   headers of the firmware in the engine: $used"
  fail=1
else
  echo "   no header of the firmware"
fi
fi

# The memory checker finds writes outside a block, which a normal host run
# survives and the X4 does not.
# css21.epub runs with the X4's lent size: the layout's tables do not fit
# beside the engine then (64-bit pointers), so they get a block of their own.
# It runs beside the renders; its result is read before the panel tests, which
# use its build.
memory_checker() {
  bad=0
if BUILD_NAME=asan XO_EXTRA_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=address" scripts/build.sh >"$ROOT/out/asan-build.txt" 2>&1; then
  if build/asan/bin/xo-render --crosspoint --pages 3 --out out/asan --cache "out/asan/cache-$$" "$FEATURE" >out/asan.txt 2>&1 \
    && build/asan/bin/xo-render --crosspoint --interrupt 7 --pages 3 --out out/asan --cache "out/asan/cache2-$$" "$FEATURE" >>out/asan.txt 2>&1 \
    && python3 -I tests/css21/make.py out/asan-css21.epub \
    && XO_LENT=48000 build/asan/bin/xo-render --crosspoint --out out/asan --cache "out/asan/cache3-$$" out/asan-css21.epub >>out/asan.txt 2>&1 \
    && ! grep -q "ERROR: AddressSanitizer\|runtime error" out/asan.txt; then
    echo "   clean"
  else
    grep -m4 "ERROR: AddressSanitizer\|runtime error" out/asan.txt | sed 's/^/   /'
    bad=1
  fi
  rm -rf "out/asan/cache-$$" "out/asan/cache2-$$" "out/asan/cache3-$$"
else
  echo "   the build failed: out/asan-build.txt"
  bad=1
fi
  return "$bad"
}
if on stress; then
  memory_checker >"$ROOT/out/memory-checker.txt" 2>&1 &
  checker=$!
fi

FONTS="--reading 12,14,16,18 XO-Bitter XO-NotoSans"
# The font builder: its own tests, and some files built again must be the
# references. The pages below need the same fonts in out/fonts.
if on engine || on fonts; then
echo "== fonts"
fonts/build.sh $FONTS >"$ROOT/out/fonts.txt" || { cat "$ROOT/out/fonts.txt"; exit 1; }
[ "$UPDATE" = 0 ] || (cd out/fonts && shasum -a 256 XO-Bitter/*.cpfont XO-NotoSans/*.cpfont) >"$GOLD/fonts.sha256"
if (cd out/fonts && shasum -a 256 -c "$GOLD/fonts.sha256") >"$ROOT/out/fonts.txt" 2>&1; then
  echo "   out/fonts is current"
else
  grep -v ': OK' "$ROOT/out/fonts.txt" | head -3 | sed 's/^/   /'
  echo "   out/fonts is not the reference: delete out/fonts/XO-Bitter and out/fonts/XO-NotoSans, and run this test again"
  fail=1
fi
fi

# The fonts in the firmware are the ones that the script builds.
if on fonts; then
  echo "== font in the firmware"
  scripts/build-builtin-font.sh --check || fail=1
fi

font_builder() {
  bad=0
  node --test fonts/tests/ >"$ROOT/out/font-tests.txt" 2>&1 || bad=1
  [ "$bad" = 0 ] || grep -B1 -A12 '^✖' "$ROOT/out/font-tests.txt" | head -40
  echo "   $(grep -c '^✔' "$ROOT/out/font-tests.txt") tests passed"
  rm -rf "$ROOT/out/font-check"
  fonts/build.sh --jobs 3 --sizes 8,14,24 --out "$ROOT/out/font-check" $FONTS >"$ROOT/out/font-check.txt" 2>&1 || bad=1
  (cd "$ROOT/out/font-check" && shasum -a 256 */*.cpfont) | while read -r line; do
    grep -qF "$line" "$GOLD/fonts.sha256" || echo "   changed: ${line#* }"
  done >"$ROOT/out/font-changed.txt"
  if [ "$bad" = 0 ] && [ ! -s "$ROOT/out/font-changed.txt" ]; then
    echo "   $(ls "$ROOT"/out/font-check/*/*.cpfont | wc -l | tr -d ' ') files built again: the same bytes"
  else
    cat "$ROOT/out/font-check.txt" "$ROOT/out/font-changed.txt" | grep 'FAILED\|Error\|changed'
    bad=1
  fi
  return "$bad"
}
if on fonts; then
  font_builder >"$ROOT/out/font-builder.txt" 2>&1 &
  fontjob=$!
fi

if on engine; then
echo "== built-in stylesheet"
scripts/gen-builtin-sheet.sh --check

echo "== font sizes"
c++ -std=c++17 -O1 -Iengine/font -Iengine/FreeInkBook/include -I../freeink-sdk/libs/font/FreeInkFont/include \
  tests/fonts-engine/sizes.cpp build/xo/obj/CpFont.o build/xo/obj/Bidi.o build/xo/obj/Ot*.o -o build/xo/bin/font-sizes
build/xo/bin/font-sizes | sed 's/^/   /'
build/xo/bin/font-sizes >/dev/null || fail=1

echo "== chapters ahead"
c++ -std=c++17 -Wall -Wextra -Werror tests/prepare-plan/plan.cpp -o build/xo/bin/prepare-plan
build/xo/bin/prepare-plan || fail=1

echo "== letters of a word"
c++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Iengine/FreeInkBook/include tests/words/places.cpp -o build/xo/bin/word-places
build/xo/bin/word-places || fail=1

echo "== hyphenation"
c++ -std=c++17 -O1 -Wall -Wextra -Iengine/FreeInkBook/include tests/hyphenation/words.cpp build/xo/obj/Hyphenator.o build/xo/obj/Languages.o -o build/xo/bin/hyph-words
build/xo/bin/hyph-words || fail=1
fi

if on stress; then
echo "== text from right to left"
if [ -f out/unicode/BidiTest.txt ]; then
  c++ -std=c++17 -O2 -Wall -Wextra -fsanitize=address,undefined -Iengine/FreeInkBook/include tests/bidi/bidi.cpp engine/FreeInkBook/src/text/Bidi.cpp -o build/xo/bin/bidi &&
    build/xo/bin/bidi out/unicode/BidiCharacterTest.txt out/unicode/BidiTest.txt || fail=1
else
  echo "   NOT TESTED: no test files of Unicode. Get them once: tests/bidi/get.sh"
fi
fi

if on engine; then
echo "== letters with separate marks"
tests/marks/run.sh out/fonts/XO-Bitter out/fonts/XO-NotoSans || fail=1
python3 -I tests/fractions.py || fail=1
python3 -I tests/clippings.py || fail=1

echo "== formulas"
python3 -I tests/formulas.py || fail=1
! on stress || python3 -I tests/formulas.py --strange 60 --seed 1 || fail=1
fi

if on stress; then
# What pictures show, against Pillow. Every picture of a library: --books LIST.
echo "== pictures"
PILLOW="$ROOT/out/font-venv/bin/python"
if "$PILLOW" -c "import PIL" 2>/dev/null; then
  "$PILLOW" -W ignore tests/images/compare.py || fail=1
else
  echo "   NOT TESTED: no Pillow. Install it once: python3 -m venv out/font-venv && out/font-venv/bin/pip install pillow"
fi
fi

# The card library of the firmware, on FAT32 images with reserved bits in the table.
if on card && [ -d "$ROOT/../.pio/libdeps/xoreader/SdFat" ]; then
  echo "== SD card library"
  "$ROOT/../test/xo_sdfat/run.sh" "" "1 2 3" || fail=1
fi
if on card && [ -x "$ROOT/../test/xo_flash_blobs/run.sh" ]; then
  echo "== flash store for layout tables"
  "$ROOT/../test/xo_flash_blobs/run.sh" "$ROOT/out/flash-blobs" || fail=1
fi
if on card && [ -x "$ROOT/../test/xo_fontlist/run.sh" ]; then
  echo "== list of the font families"
  "$ROOT/../test/xo_fontlist/run.sh" "$ROOT/out/font-list" || fail=1
fi
if on library && [ -x "$ROOT/../test/xo_release/run.sh" ]; then
  echo "== updates"
  "$ROOT/../test/xo_release/run.sh" || fail=1
fi
if on library && [ -x "$ROOT/../test/xo_select/run.sh" ]; then
  echo "== select on a page"
  "$ROOT/../test/xo_select/run.sh" || fail=1
fi
if on library && [ -x "$ROOT/../test/xo_library/run.sh" ] && ls -d "$ROOT"/../.pio/libdeps/*/ArduinoJson/src >/dev/null 2>&1; then
  echo "== library: authors, series, corrections"
  "$ROOT/../test/xo_library/run.sh" 30 || fail=1
fi

if on engine; then
# The shaper is CrossPoint's lib/OtShaper with our changes (engine/shaper/changes.patch)
# and OtSea*. When CrossPoint changes its files, apply the patch to the new ones.
echo "== scripts that need shaping"
if [ -d "$ROOT/../lib/OtShaper" ]; then
  tests/indic/shaper-patch.sh | cmp -s - engine/shaper/changes.patch || { echo "   engine/shaper is not lib/OtShaper with changes.patch: see tests/indic/shaper-patch.sh"; fail=1; }
fi
echo "== Chinese and Japanese, vertical lines"
tests/cjk/run.sh || fail=1
tests/cjk/notes.sh || fail=1
tests/ttf/last.sh || fail=1
fi
if on stress; then
if [ -d out/indic-fonts/NotoSerifSinhala ] && [ -f out/indic-fonts/NotoSerifKhmer/khmer.words ] && [ -d out/indic-fonts/NotoNaskhArabic ]; then
  for t in shape word_ends; do
    c++ -std=c++17 -O1 -Iengine/FreeInkBook/include -Iengine/font -Iengine/shaper -I../freeink-sdk/libs/font/FreeInkFont/include "tests/indic/$t.cpp" \
      -Isim/core $(ls build/xo/obj/*.o | grep -v -E 'xo_|reader.o|panel.o') -o "build/xo/bin/indic-$(echo "$t" | sed 's/word_ends/words/')" || fail=1
  done
  out/font-venv/bin/python tests/indic/compare.py --count 1500 out/indic-fonts/Noto* || fail=1
  # The same scripts with TTF fonts: each word as HarfBuzz has it, and the same pages as with the .cpfont families.
  tests/ttf/families.sh
  V=$(ls -d out/ttf-families/variable/Noto* 2>/dev/null) || echo "   NOT TESTED: variable fonts. Once: tests/ttf/families.sh --get"
  out/font-venv/bin/python tests/indic/compare.py --count 700 out/ttf-families/fixed/Noto* || fail=1
  [ -z "$V" ] || out/font-venv/bin/python tests/indic/compare.py --count 400 --weights 400,700 $V || fail=1
  [ -z "$V" ] || out/font-venv/bin/python tests/indic/compare.py --count 400 --weights 330,560 $V || fail=1
  out/font-venv/bin/python tests/ttf/filters.py build/xo/bin/indic-shape out/ttf-families/fixed/Noto* $V || fail=1
  tests/ttf/parity.sh || fail=1
  tests/ttf/run.sh || fail=1
  c++ -std=c++17 -Iengine/ttf tests/ttf/names.cpp -o build/xo/bin/ttf-names && build/xo/bin/ttf-names || fail=1
  tests/ttf/any.sh || fail=1
  [ ! -d out/gf-repo/ofl ] || python3 -I tests/ttf/google-names.py out/gf-repo build/xo/bin/ttf-names || fail=1
  python3 tests/indic/word_ends.py out/indic-fonts/NotoSerifThai out/indic-fonts/NotoSerifLao out/indic-fonts/NotoSerifKhmer out/indic-fonts/NotoSerifMyanmar || fail=1
else
  echo "   NOT TESTED: no fonts. Build them once: scripts/build-indic-fonts.sh"
fi
fi

if on engine; then
echo "== CSS probe"
rm -rf "$OUT"
mkdir -p "$OUT/renders"
probe="$(build/xo/bin/se-probe --out "$OUT/probe" build/se-probe.epub | tail -1)"
echo "   $probe"
case "$probe" in *" 0 failed"*) ;; *) grep FAIL "$OUT/probe/results.md" | sed 's/^/   /'; fail=1 ;; esac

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
CSS21="$OUT/css21.epub"
python3 -I tests/css21/make.py "$CSS21"
crossbooks="$CSS21
"
[ -f "$FEATURE" ] || { echo "no feature book at $FEATURE (run tests/se-features/build.sh)" >&2; exit 1; }
mkdir -p "$OUT/counts"
renders=""
names="css21 css21-hyphens feature feature-aa feature-plain feature-spaced feature-nocss"
render css21 "$CSS21" &
renders="$renders $!"
render css21-hyphens "$CSS21" --hyphenate &
renders="$renders $!"
render feature "$FEATURE" &
renders="$renders $!"
render feature-aa "$FEATURE" --aa &
renders="$renders $!"
# The text settings of the reader (Options in sim/core/reader.h).
render feature-plain "$FEATURE" --no-drop-caps --no-small-caps --no-oldstyle --no-ligatures \
  --line-height 1.2 --indent-pct 50 --gap-pct 50 &
renders="$renders $!"
render feature-spaced "$FEATURE" --word-space 150 --tracking 4 --align left &
renders="$renders $!"
render feature-nocss "$FEATURE" --no-book-style --focus --tracking -4 --indent-pct 100 &
renders="$renders $!"
number=0
panelbooks=""
[ -f "$GOLD/corpus.local.txt" ] || echo "   no corpus books (tests/golden/corpus.txt)"
while IFS= read -r book; do
  case "$book" in ''|'#'*) continue ;; esac
  number=$((number + 1))
  name="$(printf 'corpus-%02d' "$number")"
  if [ ! -f "$book" ]; then
    echo "   warning: skipped (not found): $name"
    continue
  fi
  names="$names $name"
  render "$name" "$book" --work 64 --pages 2 &
  renders="$renders $!"
  crossbooks="$crossbooks$book
"
  case "$number" in 3|4|5) panelbooks="$panelbooks$book
" ;; esac  # books with endnotes
done <<LIST
$(cat "$GOLD/corpus.local.txt" 2>/dev/null)
LIST
for job in $renders; do wait "$job"; done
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
  wait "$fontjob" || { cat "$ROOT/out/font-builder.txt"; fail=1; }
  exit "$fail"
fi

# The references of the books that were rendered.
for name in $names; do grep "^$name	" "$GOLD/counts.tsv" || true; done >"$OUT/golden-counts.tsv"
for name in $names; do grep "  \./$name/" "$GOLD/pages.sha256" || true; done | sort -k2 >"$OUT/golden-pages.sha256"
sort -k2 "$OUT/pages.sha256" >"$OUT/sorted-pages.sha256"

echo "== compare with tests/golden"
if ! diff -q "$OUT/golden-counts.tsv" "$OUT/counts.tsv" >/dev/null; then
  echo "   page counts changed:"
  diff "$OUT/golden-counts.tsv" "$OUT/counts.tsv" | sed 's/^/     /' || true
  fail=1
fi
changed="$(diff "$OUT/golden-pages.sha256" "$OUT/sorted-pages.sha256" | grep '^[<>]' | awk '{print $3}' | sort -u || true)"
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

echo "== page check"
tests/page-check.sh || fail=1
fi

if on fonts; then
echo "== font builder"
wait "$fontjob" || fail=1
cat "$ROOT/out/font-builder.txt"
fi

if on stress; then
echo "== memory checker (CrossPoint set-up)"
wait "$checker" || fail=1
cat "$ROOT/out/memory-checker.txt"
python3 -I tests/formulas.py --bin build/asan/bin --strange 60 --seed 3 || fail=1
"$PILLOW" -c "import PIL" 2>/dev/null && { "$PILLOW" -W ignore tests/images/compare.py --bin build/asan/bin/image-decode || fail=1; }

# Random books that nobody expects, with the memory checker. More of them:
# tests/fuzz/run.py --first N --count N.
echo "== memory of the X4"
tests/memory/run.sh || fail=1
echo "== strange books"
python3 -I tests/fuzz/run.py --count 60 --keep "$OUT/fuzz" >"$OUT/fuzz.txt" 2>&1 || fail=1
grep -v " x page: " "$OUT/fuzz.txt" | sed 's/^/   /'
python3 -I tests/marks/strange.py --count 60 --keep "$OUT/marks-strange" >"$OUT/marks-strange.txt" 2>&1 || fail=1
grep -v ": page: " "$OUT/marks-strange.txt"
if [ -d out/indic-fonts/NotoSerifSinhala ]; then
  python3 -I tests/indic/strange.py --count 84 --keep "$OUT/indic-strange" >"$OUT/indic-strange.txt" 2>&1 || fail=1
  tail -8 "$OUT/indic-strange.txt"
  python3 -I tests/indic/strange.py --ttf out/ttf-families/fixed --first 1000 --count 60 --damage 0.3 --keep "$OUT/indic-ttf" >"$OUT/indic-ttf.txt" 2>&1 || fail=1
  tail -8 "$OUT/indic-ttf.txt"
  if [ -d out/ttf-families/variable/NotoSerifKhmer ]; then
    python3 -I tests/indic/strange.py --ttf out/ttf-families/variable --first 500 --count 60 --damage 0.5 --keep "$OUT/indic-var" >"$OUT/indic-var.txt" 2>&1 || fail=1
    tail -8 "$OUT/indic-var.txt"
  fi
  # Many scripts in one book, with backup fonts: missing, damaged, wrong ones.
  if [ -f out/font-sources/wenkai-regular.ttf ] && [ -f out/font-sources/NotoSerifCJKtc-Medium.otf ]; then
    python3 -I tests/indic/strange.py --mixed --count 60 --keep "$OUT/mixed-strange" >"$OUT/mixed-strange.txt" 2>&1 || fail=1
    tail -8 "$OUT/mixed-strange.txt"
  else
    echo "   NOT TESTED: backup fonts. The font builder downloads them: fonts/build.sh XO-Bitter-CJK"
  fi
fi

python3 -I tests/bidi/strange.py --count 120 --keep "$OUT/bidi-strange" >"$OUT/bidi-strange.txt" 2>&1 || fail=1
tail -8 "$OUT/bidi-strange.txt"
if [ -d out/indic-fonts/NotoSerifHebrew ] && out/font-venv/bin/python -c "import bidi" 2>/dev/null; then
  out/font-venv/bin/python tests/bidi/order.py --count 3000 || fail=1
  for f in NotoNaskhArabic NotoNastaliqUrdu; do  # words that the shaper joins
    [ ! -d "out/indic-fonts/$f" ] || out/font-venv/bin/python tests/bidi/order.py --count 2000 --cpfont "out/indic-fonts/$f" || fail=1
  done
else
  echo "   NOT TESTED: the sequence of the letters. Once: scripts/build-indic-fonts.sh hebrew"
fi
fi

# The memory set-up of the CrossPoint firmware must give the same pages.
if on engine; then
echo "== CrossPoint set-up"
rm -rf "$OUT/crosspoint.txt"
echo "$crossbooks$FEATURE" | tr '\n' '\0' | xargs -0 scripts/check-crosspoint.sh --pages 2 >"$OUT/crosspoint.txt"
if grep -v '^PASS' "$OUT/crosspoint.txt"; then
  fail=1
else
  echo "   $(wc -l <"$OUT/crosspoint.txt" | tr -d ' ') books: every page the same as in the normal set-up"
fi
fi

# Chapters prepared in the background, with a stop at any moment.
if on stress; then
echo "== preparation with random stops"
echo "$crossbooks$FEATURE" | tr '\n' '\0' | XO_INTERRUPT=5 xargs -0 scripts/check-crosspoint.sh --pages 2 >"$OUT/interrupt5.txt" &
echo "$FEATURE" | tr '\n' '\0' | XO_NO_SWAP=1 XO_INTERRUPT=6 xargs -0 scripts/check-crosspoint.sh --pages 2 >"$OUT/interrupt6.txt" &
echo "$FEATURE" | tr '\n' '\0' | XO_LOW_MEMORY=1 XO_INTERRUPT=7 xargs -0 scripts/check-crosspoint.sh --pages 2 >"$OUT/interrupt7.txt" &
wait
cat "$OUT"/interrupt[567].txt >"$OUT/interrupt.txt"
if grep -v '^PASS' "$OUT/interrupt.txt"; then
  fail=1
else
  echo "   $(wc -l <"$OUT/interrupt.txt" | tr -d ' ') books: every page the same"
fi
fi

if on engine; then
echo "== the X4 held in each way"
# The X4 held in each way: the 1-bit frame must equal the page.
for turn in inverted landscape landscape-inverted; do
  build/xo/bin/xo-render --crosspoint --turn $turn --out "$OUT/turn-$turn" --cache "$OUT/turn-$turn/cache" "$FEATURE" >"$OUT/turn-$turn.txt" 2>&1 &
done
wait
if [ "$(cat "$OUT"/turn-*.txt | grep -c '1-bit frames: 0 pixels differ')" = 3 ]; then
  echo "   landscape and upside down: every frame the same as its page"
else
  echo "   landscape or upside down: frames differ ($OUT/turn-*.txt)"
  fail=1
fi
fi

# After a change of the settings, only the page files of the new ones stay.
if on stress; then
rm -rf "$OUT/settings"
for size in 14 16 12; do
  build/xo/bin/xo-render --crosspoint --interrupt 3 --no-png --size $size --out "$OUT/settings/out" \
    --cache "$OUT/settings/cache" "$FEATURE" >"$OUT/settings-$size.txt" 2>&1 || fail=1
done
generations="$(find "$OUT/settings/cache" -name '[0-9]*.p*' | sed -E 's|.*/([0-9a-f]{8})/[^/]*$|\1|' | sort -u | wc -l | tr -d ' ')"
if [ "$generations" = 1 ]; then
  echo "   old settings: their pages are deleted"
else
  echo "   old settings: page files of $generations settings are left"
  fail=1
fi
fi

# Endnotes, page words and definition panels (xo-panel). "text" pages are
# compared with tests/golden/panel.
if on engine; then
echo "== notes and panels"
P="$OUT/panel"
mkdir -p "$P"
printf '%s' "$panelbooks" >"$P/books.txt"
echo "$FEATURE" >>"$P/books.txt"
echo "$CSS21" >>"$P/books.txt"
n=0
while IFS= read -r book; do
  [ -n "$book" ] || continue
  n=$((n + 1))
  build/xo/bin/xo-panel --notes --limit 60 --out "$P/$n" "$book" >"$P/$n.txt" 2>&1 &
done <"$P/books.txt"
build/xo/bin/xo-panel --anchors --out "$P/anchors" "$FEATURE" >"$P/anchors.txt" 2>&1 &
build/xo/bin/xo-panel --anchors --limit 60 --out "$P/anchors2" "$(sed -n 1p "$P/books.txt")" >"$P/anchors2.txt" 2>&1 &
for kind in html txt; do
  build/xo/bin/xo-panel --text "$ROOT/tests/panel/definition.$kind" --out "$P/$kind" "$FEATURE" >"$P/$kind.txt" 2>&1 &
done
if on stress; then
  build/asan/bin/xo-panel --notes --out "$P/asan" "$FEATURE" >"$P/asan1.txt" 2>&1 &
  build/asan/bin/xo-panel --text "$ROOT/tests/panel/definition.html" --out "$P/asan2" "$FEATURE" >"$P/asan2.txt" 2>&1 &
fi
wait
# The place of every word in the source: the reading position, clippings and
# the KOReader sync use it.
echo "$crossbooks$FEATURE" >"$P/all.txt"
n=0
while IFS= read -r book; do
  n=$((n + 1))
  (build/xo/bin/xo-panel --places --limit 60 --out "$P/places$n" "$book" 2>/dev/null | tests/places.py "$book" >"$P/places$n.txt" 2>&1 || echo "  $book" >>"$P/places-failed.txt") &
done <"$P/all.txt"
wait
echo "   places: $(cat "$P"/places[0-9]*.txt | awk '/^places:/ { p += $2; w += $4; b += $(NF - 1) } END { print p " pages, " w " words, " b " wrong" }')"
if [ -f "$P/places-failed.txt" ]; then
  cat "$P/places-failed.txt"
  cat "$P"/places[0-9]*.txt | grep "^  " | head -12 | sed 's/^/   /'
  fail=1
fi
cat "$P"/[0-9]*.txt | grep "links" | sed 's/^/   /'
cat "$P"/[0-9]*.txt | grep "links" | grep -v " 0 failed" >/dev/null && fail=1
for f in "$P/anchors.txt" "$P/anchors2.txt"; do
  tail -1 "$f" | sed 's/^/   /'
  grep -q "anchors: .* 0 missing" "$f" || fail=1
done
on stress && grep -q "AddressSanitizer\|runtime error" "$P"/asan*.txt && { echo "   memory checker: errors in $P/asan*.txt"; fail=1; }
(cd "$P" && for kind in html txt; do for f in "$kind"/*.png; do echo "$kind$(basename "$f" .png) $(shasum -a 256 <"$f" | cut -c1-64)"; done; done) >"$P/text.sha256"
if [ "$UPDATE_PANEL" = 1 ] || [ ! -f "$GOLD/panel.sha256" ]; then
  cp "$P/text.sha256" "$GOLD/panel.sha256"
elif ! diff "$GOLD/panel.sha256" "$P/text.sha256" >/dev/null; then
  echo "   definition panels changed: look at $P/html, $P/txt, then UPDATE_PANEL=1 ./test.sh"
  fail=1
fi
fi

# A book with many files (tests/many-files): its lists must stay small, its
# notes must open, large pages must keep the glyph store, and with little
# memory for font tables the pages are the same or are not made at all.
if on stress; then
echo "== book with many files"
MANY="$OUT/many"
mkdir -p "$MANY"
python3 -I tests/many-files/make.py "$MANY/many-files.epub"
many() {  # NAME TABLES [options]
  name="$1"
  tables="$2"
  shift 2
  XO_PAGE_TRACE=1 XO_FONT_TABLES="$tables" build/xo/bin/xo-render "$@" --size 9 --pages 3 --out "$MANY/$name" \
    --cache "$MANY/$name-cache" "$MANY/many-files.epub" >"$MANY/$name.txt" 2>&1 || true
}
many normal 99 --work 64 &
many lean 99 --crosspoint &
many one-table 1 --crosspoint &
many no-table 0 --crosspoint &
build/xo/bin/xo-panel --notes --out "$MANY/notes" "$MANY/many-files.epub" >"$MANY/notes.txt" 2>&1 &
wait
book="$(grep -o 'book [0-9]*' "$MANY/lean.txt" | head -1 | cut -d' ' -f2)"
own="$(grep -c 'in its own block' "$MANY/lean.txt" || true)"
echo "   book data ${book:-unknown} B, $own large pages, $(sed 's/.*: //' "$MANY/notes.txt" | tail -1)"
[ "${book:-99999}" -lt 2000 ] || { echo "   the book data is too large (limit 2000 B)"; fail=1; }
[ "$own" -gt 0 ] && ! grep -q 'in the whole block' "$MANY/lean.txt" || { echo "   large pages lose the glyph store"; fail=1; }
grep -q '130 notes opened.* 0 failed' "$MANY/notes.txt" || { echo "   notes do not open"; fail=1; }
for name in lean one-table; do
  diff -rq "$MANY/normal" "$MANY/$name" 2>&1 | grep '\.png' | head -3 >"$MANY/$name-diff.txt" || true
  [ -s "$MANY/$name-diff.txt" ] && { echo "   $name: pages differ"; cat "$MANY/$name-diff.txt"; fail=1; }
done
# The index of the book (sim/core/book_index.h): 3,500 files, sorted at
# once and in parts (the same bytes); and damaged index files, which must be
# made again: no chapter may fail.
python3 -I tests/many-files/make.py "$MANY/3500-files.epub" 860 2640
index() {  # NAME FILES BOOK: renders with the cache that is there, writes the page count
  XO_INDEX_FILES="$2" build/asan/bin/xo-render --crosspoint --no-png --pages 0 --out "$MANY/$1" --cache "$MANY/$1-cache" \
    "$MANY/$3.epub" 2>&1 | grep -oE '[0-9]+ chapters.*[0-9]+ pages|(AddressSan|runtime error).*' >"$MANY/$1.txt" || true
}
damage() {  # NAME FILE OFFSET: changes 4 bytes ("" cuts the file in half)
  index "$1" 65535 many-files
  f="$(find "$MANY/$1-cache" -name "$2")"
  python3 -I - "$f" "$3" <<'PY'
import sys
name, at = sys.argv[1:]
data = bytearray(open(name, "rb").read())
if at:
    data[int(at):int(at) + 4] = b"\x5a\xa5\x5a\xa5"
else:
    del data[len(data) // 2:]
open(name, "wb").write(data)
PY
  find "$MANY/$1-cache" -name '[0-9]*.p*' -delete
  index "$1" 65535 many-files
}
index files-all 65535 3500-files &
index files-parts 300 3500-files &
damage zip-hash zip.bin 1000 &
damage zip-place zip.bin 1004 &
damage zip-cut zip.bin "" &
damage book-hash book.bin 100 &
damage book-cut book.bin "" &
damage css-rule css.bin 100 &
damage css-cut css.bin "" &
wait
for name in files-all files-parts; do
  grep -q '^861 chapters (861 ok, 0 failed)' "$MANY/$name.txt" || { echo "   $name: $(cat "$MANY/$name.txt")"; fail=1; }
done
cmp "$(find "$MANY/files-all-cache" -name zip.bin)" "$(find "$MANY/files-parts-cache" -name zip.bin)" || fail=1
for name in zip-hash zip-place zip-cut book-hash book-cut css-rule css-cut; do
  grep -q '^131 chapters (131 ok, 0 failed)' "$MANY/$name.txt" || { echo "   $name: $(cat "$MANY/$name.txt")"; fail=1; }
done
echo "   index and stylesheet: 3,500 files, 7 kinds of damage"
grep -q '(0 ok, 131 failed)' "$MANY/no-table.txt" && [ -z "$(find "$MANY/no-table-cache" -name '[0-9]*.p*')" ] ||
  { echo "   pages without kerning were saved"; fail=1; }
fi

[ -z "$BUILD_TOO" ] || echo "Files of the firmware changed: build it too (pio run -e xoreader)."
skipped=""
for g in $ALL; do on "$g" || skipped="$skipped $g"; done
[ -z "$skipped" ] || echo "not run:$skipped"
if [ -z "$skipped" ] && [ "$fail" = 0 ]; then
  echo "$ENGINE_NOW" >"$PASSED"
elif [ "$(cat "$PASSED" 2>/dev/null)" != "$ENGINE_NOW" ]; then
  echo "This engine has not passed the full suite: ./test.sh --full at the end of the work, and before a push."
fi
if [ "$fail" = 0 ]; then
  echo "== PASS in $(($(date +%s) - START)) s"
else
  echo "== FAIL (after an intended change of pages: look at them, then ./test.sh --update)"
fi
exit "$fail"
