#!/usr/bin/env python3
"""Page turns and background work from an X4 log (scripts/x4-session.sh).

  python3 -I scripts/x4-times.py out/x4-backup/NAME.log [from line]
"""
import re, sys
start = int(sys.argv[2]) if len(sys.argv) > 2 else 0
pat = [
    (r"\[(LAYOUT)\] (ch \d+: \S+ pages in \d+ ms \(.*?\)( stopped)?)", None),
    (r"\[(PREP)\] (ch \d+: \S+ pages in \d+ ms \(.*?\)( stopped)?)", None),
    (r"\[(PREP)\] (stopped .*|end: .*)", None),
    (r"\[(PAGE)\] (ch \d+ p \d+ drawn in \d+ ms)", None),
    (r"(\[HOST\]) (send .*)", None),
    (r"(refresh) \((\d+ ms)\)", None),
    (r"(TURN)\] (.*)", None),
    (r"(panic|abort|Backtrace|Guru)(.*)", None),
    (r"(after preparation|after layout|after draw): (free \d+, min \d+, largest \d+)", None),
    (r"\[(ERR)\] (.*)", None),
]
for n, line in enumerate(open(sys.argv[1], errors="replace")):
    if n < start:
        continue
    for p, _ in pat:
        m = re.search(p, line)
        if m:
            t = re.search(r"\[(\d+)\]", line)
            print(f"{n:5} {t.group(1) if t else '':>8} {m.group(1):8} {m.group(2)}"[:170])
            break
