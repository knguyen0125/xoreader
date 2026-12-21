#!/bin/sh
# One X4 test session: (flash,) record and take commands (scripts/x4-drive.py).
#
#   scripts/x4-session.sh NAME [firmware.bin]
#
# Log: out/x4-backup/NAME.log, commands: out/x4-backup/drive.cmds,
# screenshots: out/x4-backup/NAME/. Runs until it is stopped (3 hours).
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
D="$ROOT/out/x4-backup"
rm -f "$D/drive.cmds" "$D/$1.log"
[ -n "$2" ] && cp "$2" "$D/xoreader-cp-poc.bin" && set -- "$1" --flash "$D/xoreader-cp-poc.bin"
name="$1"; shift
exec "$HOME/.platformio/penv/bin/python" "$ROOT/scripts/x4-drive.py" --log "$D/$name.log" --cmds "$D/drive.cmds" \
  --shots "$D/$name" --minutes 180 "$@"
