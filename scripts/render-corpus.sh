#!/bin/sh
# Runs xo-render over a folder of EPUBs (report only) and the full page set of
# one sample book, then writes out/corpus/summary.md and summary.json.
#
#   scripts/render-corpus.sh [EPUB_FOLDER] [SAMPLE_BOOK.epub]
#   XO_ARGS="--cpfont out/fonts/ND_Bitter_M_SC" TAG=cpfont scripts/render-corpus.sh
#
# Defaults: ~/books/dist (compatible SE builds only, no
# _advanced or kepub files), and the first book found there as the sample.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
CORPUS="${1:-$HOME/books/dist}"
OUT="$ROOT/out/corpus-${VARIANT:-xo}${TAG:+-$TAG}"
VARIANT="${VARIANT:-xo}"
BIN="$ROOT/build/$VARIANT/bin/xo-render"
[ -x "$BIN" ] || VARIANT="$VARIANT" "$ROOT/scripts/build.sh"
rm -rf "$OUT"
mkdir -p "$OUT"

LIST="$OUT/books.txt"
find "$CORPUS" -name '*.epub' ! -name '*_advanced.epub' ! -name '*.kepub.epub' | sort > "$LIST"
SAMPLE="${2:-$(head -1 "$LIST")}"

while IFS= read -r book; do
  "$BIN" $XO_ARGS --no-png --out "$OUT/reports" --cache "$OUT/cache" "$book" >> "$OUT/run.log" 2>&1 || true
done < "$LIST"

"$BIN" $XO_ARGS --mode all --pages 3 --out "$OUT/sample" --cache "$OUT/cache" "$SAMPLE" >> "$OUT/run.log" 2>&1 || true

python3 -I "$ROOT/scripts/summarize_corpus.py" "$OUT/reports" "$OUT/summary.md" "$OUT/summary.json"
echo "sample pages: $OUT/sample"
