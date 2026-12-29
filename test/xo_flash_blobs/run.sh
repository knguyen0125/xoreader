#!/bin/sh
# Tests the flash store for layout tables and word lists (random.cpp).
set -e
cd "$(dirname "$0")/../.."
OUT="${1:-xoreader/out/flash-blobs}"
mkdir -p "$OUT"
c++ -std=gnu++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -DXO_ENGINE=1 -DFLASH_BLOB_CACHE_EXTERNAL_BACKEND=1 \
  -Itest/flash_blob_cache/stubs -Ilib/EpdFont -Ilib -Ilib/Utf8 -Ilib/Fnv1a -Ilib/Common test/xo_flash_blobs/random.cpp lib/EpdFont/FlashBlobCache.cpp -o "$OUT/random"
"$OUT/random" "${2:-3000}"
