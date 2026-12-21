#!/bin/sh
# Queues key presses for a running scripts/x4-session.sh.
#   scripts/x4-keys.sh BACK:8 NEXT*5:1 CONFIRM:12 SHOT
# KEY[*count][:seconds to wait after each]; SHOT takes a screenshot.
CMDS="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)/out/x4-backup/drive.cmds"
set -f
for a in "$@"; do
  wait_s=1; count=1
  case "$a" in *:*) wait_s="${a##*:}"; a="${a%:*}" ;; esac
  case "$a" in *\**) count="${a##*\*}"; a="${a%\**}" ;; esac
  while [ "$count" -gt 0 ]; do
    if [ "$a" = SHOT ]; then echo "CMD:SCREENSHOT"; else echo "CMD:KEY $a"; fi
    echo "SLEEP $wait_s"
    count=$((count - 1))
  done
done >>"$CMDS"
