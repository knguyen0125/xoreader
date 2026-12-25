#!/bin/sh
# Downloads the tables and tests of Unicode for tests/bidi, tools/gen_bidi.py and tools/shaper/gen_rtl.py, once.
D="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)/out/unicode"
mkdir -p "$D" && cd "$D" || exit 1
for f in BidiTest BidiCharacterTest BidiBrackets BidiMirroring ArabicShaping extracted/DerivedBidiClass; do
  [ -f "$(basename "$f").txt" ] || curl -sfLO "https://www.unicode.org/Public/16.0.0/ucd/$f.txt" || exit 1
done
ls "$D"
