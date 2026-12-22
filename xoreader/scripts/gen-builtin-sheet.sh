#!/bin/sh
# Writes engine/FreeInkBook/src/css/BuiltInSheet.inc (the built-in stylesheet
# as constant tables). With --check, fails when the committed file is stale.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BOOK="$ROOT/engine/FreeInkBook"
TMP="$(mktemp -d)"
[ -f "$ROOT/build/xo/obj/miniz_impl.o" ] || "$ROOT/scripts/build.sh" >/dev/null
c++ -std=c++17 -DXO_NO_COMPILED_SHEET -I"$BOOK/include" -I"$BOOK/third_party/miniz" \
  -I"$ROOT/../freeink-sdk/libs/font/FreeInkFont/include" "$BOOK/tools/gen_builtin_sheet.cpp" \
  "$BOOK/src/css/Css.cpp" "$BOOK/src/epub/ZipCatalog.cpp" "$ROOT/build/xo/obj/miniz_impl.o" -o "$TMP/gen"
"$TMP/gen" > "$TMP/BuiltInSheet.inc"
if [ "$1" = "--check" ]; then
  cmp -s "$TMP/BuiltInSheet.inc" "$BOOK/src/css/BuiltInSheet.inc" || { echo "BuiltInSheet.inc is stale: run scripts/gen-builtin-sheet.sh" >&2; exit 1; }
  echo "BuiltInSheet.inc is current"
else
  cp "$TMP/BuiltInSheet.inc" "$BOOK/src/css/BuiltInSheet.inc"
  echo "wrote $BOOK/src/css/BuiltInSheet.inc"
fi
rm -rf "$TMP"
