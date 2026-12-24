#!/bin/bash
# Builds the reader core for a browser: build/web/xo_web.{mjs,wasm}. The page of
# the font builder shows its preview with it. Does nothing when the files are
# newer than the sources. Uses emcc from the PATH, or Docker.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/web"
FONT="$ROOT/../freeink-sdk/libs/font/FreeInkFont"
BOOK="$ROOT/engine/FreeInkBook"
EMSDK=4.0.23

if [ -f "$OUT/xo_web.wasm" ] && [ -z "$(find "$ROOT/engine" "$ROOT/sim/core" "$ROOT/sim/web" "$0" -type f -newer "$OUT/xo_web.wasm" | head -1)" ]; then
  exit 0
fi
[ -f "$FONT/src/TtfFont.cpp" ] || { echo "freeink-sdk is missing: run git submodule update --init" >&2; exit 1; }
if ! command -v emcc >/dev/null; then
  command -v docker >/dev/null || { echo "The preview needs Docker or Emscripten $EMSDK" >&2; exit 1; }
  TAG="$EMSDK"; [ "$(uname -m)" = arm64 ] && TAG="$EMSDK-arm64"
  REPO="$(cd "$ROOT/.." && pwd)"
  mkdir -p "$OUT"
  exec docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$REPO:/x" "emscripten/emsdk:$TAG" "/x/${ROOT#"$REPO"/}/scripts/build-web.sh"
fi

mkdir -p "$OUT/obj"
FLAGS=(-O3 -DFREEINK_BOOK_SMALL=1 -DFREEINK_FONT_ADVANCE_SLOTS=256 -DFREEINK_FONT_GLYPH_SLOTS=64
  -I"$BOOK/include" -I"$BOOK/third_party/expat" -I"$BOOK/third_party/miniz" -I"$BOOK/third_party/libunibreak"
  -I"$BOOK/third_party/pngle" -I"$BOOK/third_party/tjpgd" -I"$BOOK/third_party/stb" -I"$FONT/include"
  -I"$FONT/third_party/stb" -I"$ROOT/engine/font")
JOBS=()
for src in "$BOOK"/src/vendor/{miniz_impl,expat_xmlparse,expat_xmlrole,expat_xmltok,unibreak_impl,pngle_impl,tjpgd_impl}.c; do
  emcc "${FLAGS[@]}" -std=c99 -c "$src" -o "$OUT/obj/$(basename "$src" .c).o" & JOBS+=($!)
done
for src in "$BOOK"/src/{FreeInkBook,BookCatalog}.cpp "$BOOK"/src/epub/{ZipCatalog,XmlSax,PackageParsers,ImageProbe}.cpp \
  "$BOOK"/src/text/{EntityFilter,Hyphenator,Languages,Compose,Bidi}.cpp "$BOOK/src/css/Css.cpp" "$BOOK/src/layout/ChapterLayout.cpp" \
  "$BOOK/src/cache/PageCache.cpp" "$BOOK"/src/render/{ImageRenderer,PageRenderer}.cpp "$FONT/src/TtfFont.cpp" \
  "$ROOT"/sim/core/{host_storage,reader,panel,book_index}.cpp "$ROOT/engine/font/CpFont.cpp" "$ROOT/sim/web/xo_web.cpp"; do
  em++ "${FLAGS[@]}" -std=c++17 -c "$src" -o "$OUT/obj/$(basename "$src" .cpp).o" & JOBS+=($!)
done
for job in "${JOBS[@]}"; do wait "$job"; done
em++ -O3 "$OUT"/obj/*.o -sEXPORT_ES6 -sENVIRONMENT=web,worker -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=1MB -sFORCE_FILESYSTEM \
  -sINCOMING_MODULE_JS_API=wasmBinary,locateFile,print,printErr -sEXPORTED_FUNCTIONS=_malloc,_free \
  -sEXPORTED_RUNTIME_METHODS=FS,HEAPU8,UTF8ToString -o "$OUT/xo_web.mjs"
touch "$OUT/xo_web.wasm"
echo "built $OUT/xo_web.wasm"
