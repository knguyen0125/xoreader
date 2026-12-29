#!/bin/sh
# Builds the XOReader simulator on the host: the book engine, FreeInkFont from
# the repository's freeink-sdk submodule, the simulator core, xo-render, xo-sim
# (needs SDL2) and the SE probe. Same compiler style as the FreeInk host tests.
#
#   scripts/build.sh
#   PROFILE=standard scripts/build.sh   # default PROFILE=small, the X4 profile
#   BUILD_NAME=asan scripts/build.sh    # another output folder
#
# Output: build/<name>/bin (default name: xo)
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
FONT="$ROOT/../freeink-sdk/libs/font/FreeInkFont"
BOOK="$ROOT/engine/FreeInkBook"
BUILD="$ROOT/build/${BUILD_NAME:-xo}"
mkdir -p "$BUILD/obj" "$BUILD/bin"

if [ ! -f "$FONT/src/TtfFont.cpp" ]; then
  echo "freeink-sdk is missing: run git submodule update --init" >&2
  exit 1
fi

# The glyph cache sizes are set here for every file. FreeInkBook's
# render/TtfFont.h sets them for its own includers only, so TtfFont.cpp would
# otherwise compile with different values (512/128) than its users.
case "${PROFILE:-small}" in
  small) PROFILE_FLAG="-DFREEINK_BOOK_SMALL=1 -DFREEINK_FONT_ADVANCE_SLOTS=256 -DFREEINK_FONT_GLYPH_SLOTS=64" ;;
  standard) PROFILE_FLAG="" ;;
  large) PROFILE_FLAG="-DFREEINK_BOOK_LARGE=1 -DFREEINK_FONT_ADVANCE_SLOTS=2048 -DFREEINK_FONT_GLYPH_SLOTS=512" ;;
  *) echo "PROFILE must be small, standard or large" >&2; exit 1 ;;
esac

INCLUDES="-I$BOOK/include -I$BOOK/third_party/expat -I$BOOK/third_party/miniz -I$BOOK/third_party/libunibreak \
  -I$BOOK/third_party/pngle -I$BOOK/third_party/tjpgd -I$BOOK/third_party/stb -I$FONT/include -I$FONT/third_party/stb -I$ROOT/engine/font -I$ROOT/engine/shaper -I$ROOT/engine/ttf"
OPT="${OPT:--O2}"

# Vendored C libraries.
for src in miniz_impl expat_xmlparse expat_xmlrole expat_xmltok unibreak_impl pngle_impl tjpgd_impl; do
  cc $OPT -std=c99 $INCLUDES -c "$BOOK/src/vendor/$src.c" -o "$BUILD/obj/$src.o"
done

cc $OPT -std=c99 -w -c "$ROOT/engine/ttf/raster/third_party/freetype/ftgrays.c" -o "$BUILD/obj/ftgrays.o"

# FreeInkBook + FreeInkFont, as the FreeInk host tests build them, plus the simulator core.
SDK_SRCS="$BOOK/src/FreeInkBook.cpp $BOOK/src/BookCatalog.cpp $BOOK/src/epub/ZipCatalog.cpp $BOOK/src/epub/XmlSax.cpp \
  $BOOK/src/epub/PackageParsers.cpp $BOOK/src/epub/ImageProbe.cpp $BOOK/src/text/EntityFilter.cpp \
  $BOOK/src/text/Hyphenator.cpp $BOOK/src/text/Languages.cpp $BOOK/src/text/Compose.cpp $BOOK/src/text/Bidi.cpp $BOOK/src/css/Css.cpp $BOOK/src/layout/ChapterLayout.cpp \
  $BOOK/src/cache/PageCache.cpp $BOOK/src/render/ImageRenderer.cpp $BOOK/src/render/JpegScans.cpp $FONT/src/TtfFont.cpp $BOOK/src/render/PageRenderer.cpp"
CORE_SRCS="$ROOT/sim/core/host_storage.cpp $ROOT/sim/core/png.cpp $ROOT/sim/core/reader.cpp $ROOT/sim/core/panel.cpp $ROOT/sim/core/book_index.cpp $ROOT/engine/font/CpFont.cpp $ROOT/sim/core/host_ttf.cpp $(ls "$ROOT"/engine/ttf/*.cpp "$ROOT"/engine/ttf/raster/*.cpp) $(ls "$ROOT"/engine/shaper/*.cpp)"
CXX_FLAGS="$OPT -std=c++17 -Wall -Wextra $PROFILE_FLAG ${XO_EXTRA_FLAGS:-} $INCLUDES"

OBJS=""
rm -f "$BUILD/failed"
for src in $SDK_SRCS $CORE_SRCS; do
  obj="$BUILD/obj/$(basename "$src" .cpp).o"
  { c++ $CXX_FLAGS -c "$src" -o "$obj" || touch "$BUILD/failed"; } &
  OBJS="$OBJS $obj"
done
wait
if [ -f "$BUILD/failed" ]; then exit 1; fi
C_OBJS="$BUILD/obj/miniz_impl.o $BUILD/obj/expat_xmlparse.o $BUILD/obj/expat_xmlrole.o $BUILD/obj/expat_xmltok.o \
  $BUILD/obj/unibreak_impl.o $BUILD/obj/pngle_impl.o $BUILD/obj/tjpgd_impl.o $BUILD/obj/ftgrays.o"

c++ $CXX_FLAGS -Werror "$ROOT/sim/headless/xo_render.cpp" $OBJS $C_OBJS -o "$BUILD/bin/xo-render"
echo "built $BUILD/bin/xo-render (profile ${PROFILE:-small})"
c++ $CXX_FLAGS -Werror "$ROOT/sim/headless/xo_panel.cpp" $OBJS $C_OBJS -o "$BUILD/bin/xo-panel"
c++ $CXX_FLAGS -Werror "$ROOT/sim/headless/xo_check.cpp" $OBJS $C_OBJS -o "$BUILD/bin/xo-check"
c++ $CXX_FLAGS -Werror "$ROOT/tests/images/decode.cpp" $OBJS $C_OBJS -o "$BUILD/bin/image-decode"

if [ -f "$ROOT/tests/se-probe/se_probe.cpp" ]; then
  c++ $CXX_FLAGS -Werror "$ROOT/tests/se-probe/se_probe.cpp" $OBJS $C_OBJS -o "$BUILD/bin/se-probe"
  echo "built $BUILD/bin/se-probe"
fi

if [ -f "$ROOT/sim/sdl/xo_sim.cpp" ]; then
  if command -v sdl2-config >/dev/null 2>&1; then
    c++ $CXX_FLAGS -Werror $(sdl2-config --cflags) "$ROOT/sim/sdl/xo_sim.cpp" $OBJS $C_OBJS $(sdl2-config --libs) \
      -o "$BUILD/bin/xo-sim"
    echo "built $BUILD/bin/xo-sim"
  else
    echo "skipped xo-sim: sdl2-config not found (brew install sdl2)" >&2
  fi
fi
