#!/bin/sh
# Tests the Library of XOReader (lib/XoLibrary): names, package files, corrections
# the sorted lists, the marks of opened books, the reading time, and the next book to read.
#   test/xo_library/run.sh [NUMBER OF RANDOM LIBRARIES]
set -e
cd "$(dirname -- "$0")/../.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
JSON="$(ls -d .pio/libdeps/*/ArduinoJson/src | head -1)"
for f in xmlparse xmltok xmlrole; do cc -c -O1 -w -Ilib/expat -DXML_GE=0 -DXML_CONTEXT_BYTES=0 lib/expat/$f.c -o "$OUT/$f.o" & done
wait
FLAGS="-std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Itest/library_builder/stubs -Ilib/XoLibrary -Ilib/LibraryIndex -Ilib/Utf8 -Ilib/expat -Ilib/Serialization -I$JSON"
for f in lib/XoLibrary/XoNames.cpp lib/XoLibrary/XoBookDetails.cpp lib/XoLibrary/XoBooks.cpp lib/XoLibrary/XoCorrections.cpp lib/XoLibrary/XoLists.cpp lib/XoLibrary/XoShelf.cpp lib/XoLibrary/XoStats.cpp lib/XoLibrary/XoCrossInk.cpp lib/XoLibrary/XoNextBook.cpp lib/LibraryIndex/LibraryText.cpp lib/Utf8/Utf8.cpp \
  test/xo_library/names.cpp test/xo_library/opf.cpp test/xo_library/lists.cpp test/xo_library/shelf.cpp test/xo_library/stats.cpp test/xo_library/crossink.cpp test/xo_library/next.cpp; do
  c++ $FLAGS -c "$f" -o "$OUT/$(basename "$f" .cpp).o" || touch "$OUT/bad" &
done
wait
[ ! -f "$OUT/bad" ]
LIB="$OUT/Xo*.o $OUT/LibraryText.o $OUT/Utf8.o $OUT/xml*.o"
for t in names opf lists shelf stats crossink next; do c++ -fsanitize=address,undefined "$OUT/$t.o" $LIB -o "$OUT/$t" & done
wait
[ -z "$KEEP" ] || cp "$OUT/lists" "$KEEP"
# At the same time; the output of each in one piece.
for t in names opf shelf stats crossink next; do { "$OUT/$t" >"$OUT/$t.txt" 2>&1 || touch "$OUT/bad"; } & done
{ "$OUT/lists" ${1:-60} >"$OUT/lists.txt" 2>&1 || touch "$OUT/bad"; } &
wait
for t in names opf lists shelf stats crossink next; do cat "$OUT/$t.txt"; done
[ ! -f "$OUT/bad" ]
