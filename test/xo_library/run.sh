#!/bin/sh
# Tests the Library of XOReader (lib/XoLibrary): names, package files, corrections
# and the sorted lists.
#   test/xo_library/run.sh [NUMBER OF RANDOM LIBRARIES]
set -e
cd "$(dirname -- "$0")/../.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
JSON="$(ls -d .pio/libdeps/*/ArduinoJson/src | head -1)"
for f in xmlparse xmltok xmlrole; do cc -c -O1 -w -Ilib/expat -DXML_GE=0 -DXML_CONTEXT_BYTES=0 lib/expat/$f.c -o "$OUT/$f.o" & done
wait
FLAGS="-std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Itest/library_builder/stubs -Ilib/XoLibrary -Ilib/LibraryIndex -Ilib/Utf8 -Ilib/expat -Ilib/Serialization -I$JSON"
for f in lib/XoLibrary/XoNames.cpp lib/XoLibrary/XoBookDetails.cpp lib/XoLibrary/XoBooks.cpp lib/XoLibrary/XoCorrections.cpp lib/XoLibrary/XoLists.cpp lib/LibraryIndex/LibraryText.cpp lib/Utf8/Utf8.cpp \
  test/xo_library/names.cpp test/xo_library/opf.cpp test/xo_library/lists.cpp; do
  c++ $FLAGS -c "$f" -o "$OUT/$(basename "$f" .cpp).o" || touch "$OUT/bad" &
done
wait
[ ! -f "$OUT/bad" ]
LIB="$OUT/Xo*.o $OUT/LibraryText.o $OUT/Utf8.o $OUT/xml*.o"
for t in names opf lists; do c++ -fsanitize=address,undefined "$OUT/$t.o" $LIB -o "$OUT/$t" & done
wait
for t in names opf; do "$OUT/$t" || touch "$OUT/bad"; done
[ -z "$KEEP" ] || cp "$OUT/lists" "$KEEP"
"$OUT/lists" ${1:-60} || touch "$OUT/bad"
[ ! -f "$OUT/bad" ]
