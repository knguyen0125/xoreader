#!/bin/sh
# Queues key presses for a running scripts/x4-session.sh.
#   scripts/x4-keys.sh BACK:8 NEXT*5:1 CONFIRM:12 SHOT
# KEY[*count][:seconds to wait after each]; SHOT takes a screenshot;
# KEY+count:seconds presses the key that often without a look at the screen
# between the presses: NEXT+6:0.15.
# @NAME waits until the screen NAME is open (Home, EpubReader, EpubReaderMenu,
# XoPrepare...), 30 s at most, and drops the other commands if it is not.
# Start each command line with one.
CMDS="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)/out/x4-backup/drive.cmds"
set -f
for a in "$@"; do
  wait_s=1; count=1
  case "$a" in @*) echo "EXPECT ${a#@} 30"; continue ;; esac
  case "$a" in CMD:*) echo "write $a into $CMDS: only names of keys here" >&2; exit 2 ;; esac
  case "$a" in *:*) wait_s="${a##*:}"; a="${a%:*}" ;; esac
  case "$a" in *+*) echo "BURST ${a##*+} $wait_s ${a%+*}"; echo "SLEEP 1"; continue ;; esac
  case "$a" in *\**) count="${a##*\*}"; a="${a%\**}" ;; esac
  while [ "$count" -gt 0 ]; do
    if [ "$a" = SHOT ]; then echo "CMD:SCREENSHOT"; else echo "CMD:KEY $a"; fi
    echo "SLEEP $wait_s"
    count=$((count - 1))
  done
done >>"$CMDS"
