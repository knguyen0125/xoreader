#!/usr/bin/env bash
# Builds font_core.c with FreeType and HarfBuzz into ../src/core/wasm/font_core.{mjs,wasm}.
# The result is in git: only a change of font_core.c or of a version needs this
# script. It uses emcc from the PATH, or Docker.
#
# The versions decide the pixels. FreeType 2.13.2 with HarfBuzz is what the
# first fonts of XOReader were made with (freetype-py 2.5.1), and the auto-hinter
# asks HarfBuzz which characters a script has. After a change of a version, the
# test against the reference fonts fails: look at the letters before you accept it.
#
# After wasm/build.sh of crosspoint-tools (MIT, ../LICENSE-crosspoint-tools).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
WORK="$ROOT/build/font-wasm"
OUT="$HERE/../src/core/wasm"
EMSDK=4.0.23

if ! command -v emcc >/dev/null; then
  TAG="$EMSDK"; [ "$(uname -m)" = arm64 ] && TAG="$EMSDK-arm64"
  mkdir -p "$WORK" "$OUT"
  exec docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:/x" "emscripten/emsdk:$TAG" /x/fonts/wasm/build.sh
fi

export CMAKE_POLICY_VERSION_MINIMUM=3.5
FT=2.13.2
FT_SHA=12991c4e55c506dd7f9b765933e62fd2be2e06d421505d7950a132e4f1bb484d
HB=14.5.0
HB_SHA=b7132e148358a45185c9feafd049dbaf243649d3c44414b3534d9c95d18592b9
PREFIX="$WORK/prefix"
JOBS="$(getconf _NPROCESSORS_ONLN)"
mkdir -p "$WORK" "$OUT" "$PREFIX"

fetch() {  # url sha256
  local file="$WORK/$(basename "$1")"
  [ -f "$file" ] || { curl -sSfL -o "$file.part" "$1" && mv "$file.part" "$file"; }
  echo "$2  $file" | sha256sum -c - >/dev/null
  [ -d "${file%.tar.xz}" ] || tar -xf "$file" -C "$WORK"
}
fetch "https://download.savannah.gnu.org/releases/freetype/freetype-$FT.tar.xz" $FT_SHA
# The curve method that FreeType uses on 64-bit computers: with the other one,
# single pixels of a few symbols are different from the first fonts.
sed -i 's/^#  define BEZIER_USE_DDA  0$/#  define BEZIER_USE_DDA  1/' "$WORK/freetype-$FT/src/smooth/ftgrays.c"
fetch "https://github.com/harfbuzz/harfbuzz/releases/download/$HB/harfbuzz-$HB.tar.xz" $HB_SHA

COMMON=(-DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_PREFIX="$PREFIX"
  -DCMAKE_FIND_ROOT_PATH="$PREFIX" -DCMAKE_PREFIX_PATH="$PREFIX")
FT_OPTIONS=("${COMMON[@]}" -DFT_DISABLE_ZLIB=TRUE -DFT_DISABLE_BZIP2=TRUE -DFT_DISABLE_PNG=TRUE -DFT_DISABLE_BROTLI=TRUE)

# FreeType needs HarfBuzz, and HarfBuzz needs FreeType: FreeType is built twice.
if [ ! -f "$PREFIX/lib/libharfbuzz-subset.a" ]; then
  emcmake cmake -S "$WORK/freetype-$FT" -B "$WORK/ft1" "${FT_OPTIONS[@]}" -DFT_DISABLE_HARFBUZZ=TRUE
  cmake --build "$WORK/ft1" -j "$JOBS" && cmake --install "$WORK/ft1"
  emcmake cmake -S "$WORK/harfbuzz-$HB" -B "$WORK/hb" "${COMMON[@]}" -DHB_HAVE_FREETYPE=ON -DHB_HAVE_GLIB=OFF \
    -DHB_HAVE_ICU=OFF -DHB_BUILD_SUBSET=ON -DHB_BUILD_TESTS=OFF -DHB_BUILD_UTILS=OFF
  cmake --build "$WORK/hb" -j "$JOBS" && cmake --install "$WORK/hb"
fi
if [ ! -f "$WORK/ft2/libfreetype.a" ]; then
  emcmake cmake -S "$WORK/freetype-$FT" -B "$WORK/ft2" "${FT_OPTIONS[@]}" -DFT_REQUIRE_HARFBUZZ=TRUE \
    -DHarfBuzz_INCLUDE_DIR="$PREFIX/include/harfbuzz" -DHarfBuzz_LIBRARY="$PREFIX/lib/libharfbuzz.a"
  cmake --build "$WORK/ft2" -j "$JOBS"
  grep -q "^#define FT_CONFIG_OPTION_USE_HARFBUZZ" "$WORK/ft2/include/freetype/config/ftoption.h"
fi

emcc "$HERE/font_core.c" "$WORK/ft2/libfreetype.a" "$PREFIX/lib/libharfbuzz-subset.a" "$PREFIX/lib/libharfbuzz.a" \
  -I "$WORK/freetype-$FT/include" -I "$WORK/harfbuzz-$HB/src" -O3 -Wall -Wextra \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,worker -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sFILESYSTEM=0 \
  -sINCOMING_MODULE_JS_API=wasmBinary,locateFile \
  -sEXPORTED_FUNCTIONS=_xf_init,_xf_face_new,_xf_face_free,_xf_set_size,_xf_metrics,_xf_top,_xf_render,_xf_instance,_malloc,_free \
  -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32,HEAPU32,HEAPF32 -o "$OUT/font_core.mjs"
ls -la "$OUT"
