#!/bin/sh
# Tests the rules of "Select" on a page (src/activities/reader/XoSelect.h).
set -e
cd "$(dirname -- "$0")/../.."
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined test/xo_select/select.cpp -o "$OUT/select"
"$OUT/select"
