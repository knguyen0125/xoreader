#!/bin/sh
# Tests what the update function of XOReader offers (src/network/XoRelease.h).
set -e
cd "$(dirname -- "$0")/../.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ilib/JsonParser -Ifreeink-sdk/libs/network/JsonSax/include \
  test/xo_release/release.cpp lib/JsonParser/ReleaseJsonParser.cpp freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp -o "$OUT/release"
"$OUT/release"
