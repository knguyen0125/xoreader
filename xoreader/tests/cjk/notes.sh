#!/bin/sh
# Notes with other scripts than the text of the book get the same treatment as the text:
# the notes alone must ask for the same fonts as the file of the notes as a chapter, and
# kinds.bin must know them for the next opening.
#
#   tests/cjk/notes.sh [BIN]      BIN: build/xo/bin
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
B="${1:-build/xo/bin}"; F="out/font-release/card/fonts"; D="$ROOT/out/notes-check"
[ -d "$F/NotoSerifCJK" ] || { echo "   NOT TESTED: no $F. Build it once: scripts/build-font-release.py"; exit 0; }
rm -rf "$D"; mkdir -p "$D"; python3 -I tests/cjk/notes.py "$D/notes.epub" || exit 1
XO_BACKUP="chinese=$F/NotoSerifCJK:japanese=$F/NotoSerifCJK:korean=$F/NotoSerifCJK:thai=$F/NotoSerifThai:khmer=$F/NotoSerifKhmer:devanagari=$F/NotoSerifDevanagari:hebrew=$F/NotoSerifHebrew:arabic=$F/NotoNaskhArabic:tamil=$F/NotoSerifTamil"
export XO_BACKUP
"$B/xo-panel" --notes --limit 1 --cpfont "$F/Bitter" --out "$D/notes" "$D/notes.epub" >"$D/notes.txt" 2>&1 &
"$B/xo-render" --cpfont "$F/Bitter" --out "$D/text" --cache "$D/text/cache" "$D/notes.epub" >"$D/text.txt" 2>&1 &
wait
kinds() { f="$(find "$D/$1" -name kinds.bin | head -1)"; [ -z "$f" ] || od -An -tx4 -j4 -N4 "$f" | tr -d ' '; }
notes="$(kinds notes)"; text="$(kinds text)"; bad=0
# Bit 16 is Chinese: without it the test itself does not work.
[ -n "$notes" ] && [ "$notes" = "$text" ] && [ $((0x$notes >> 16 & 1)) = 1 ] || bad=1
echo "   fonts for notes: kinds $notes in the notes, $text in a chapter with the same text, faults: $bad"
exit $bad
