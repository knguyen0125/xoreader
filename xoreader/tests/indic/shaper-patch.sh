#!/bin/sh
# Shows our changes to CrossPoint's shaper. After an intended change:
#   tests/indic/shaper-patch.sh > engine/shaper/changes.patch
cd "$(dirname -- "$0")/../../.."
for f in lib/OtShaper/*.cpp lib/OtShaper/*.h; do
  diff -u -L "a/$(basename "$f")" -L "b/$(basename "$f")" "$f" "xoreader/engine/shaper/$(basename "$f")"
done
exit 0
