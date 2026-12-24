#!/bin/sh
# Tests SdFat with our patches on FAT32 images with reserved bits.
#   test/xo_sdfat/run.sh [SDFAT_FOLDER] [SEEDS]
# SDFAT_FOLDER: the library of the last firmware build, by default.
set -e
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
SDFAT="${1:-$ROOT/.pio/libdeps/xoreader/SdFat}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
# Only the file system part is in use: these stand for the headers of Arduino.
cat >"$OUT/SPI.h" <<'H'
#pragma once
#include <stddef.h>
#include <stdint.h>
class __FlashStringHelper;
typedef uint8_t SdCsPin_t;
#define MSBFIRST 1
#define SPI_MODE0 0
#define SS 0
struct SPISettings {
  SPISettings(uint32_t = 0, int = 0, int = 0) {}
};
struct SPIClass {
  void begin() {}
  void end() {}
  void beginTransaction(SPISettings) {}
  void endTransaction() {}
  uint8_t transfer(uint8_t) { return 0xFF; }
  void transfer(void*, size_t) {}
  void transfer(const void*, void*, size_t) {}
};
static SPIClass SPI;
inline uint32_t millis() { return 0; }
inline uint32_t micros() { return 0; }
inline void yield() {}
H
c++ -std=c++17 -include "$OUT/SPI.h" -I"$OUT" -O1 -g -w -fsanitize=address -DENABLE_ARDUINO_FEATURES=0 -DENABLE_ARDUINO_SERIAL=0 -DENABLE_ARDUINO_STRING=0 \
  -DUSE_BLOCK_DEVICE_INTERFACE=1 -DUSE_UTF8_LONG_NAMES=1 -DUSE_SEPARATE_FAT_CACHE=1 -I"$SDFAT/src" \
  "$ROOT/test/xo_sdfat/reserved_bits.cpp" "$SDFAT"/src/FatLib/*.cpp "$SDFAT"/src/common/*.cpp -o "$OUT/test"
bad=0
for seed in ${2:-1 2 3 4 5 6 7 8}; do "$OUT/test" "$OUT/card.img" "$seed" || bad=1; done
exit $bad
