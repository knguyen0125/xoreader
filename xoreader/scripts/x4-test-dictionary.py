#!/usr/bin/env python3
"""Queues a small StarDict test dictionary for a running scripts/x4-session.sh.

It goes to /dictionaries/xo-test on the SD card and is used until the restart
(the setting is not saved). Every definition is test text. Usage:
  scripts/x4-test-dictionary.py [html|text] WORD...
"""
import os, struct, sys

kind, words = sys.argv[1], sorted(set(sys.argv[2:]), key=lambda w: w.encode().lower())
idx = data = b""
for n, w in enumerate(words):
    if kind == "html":
        d = ("<i>test entry %d</i><br><b>1.</b> A test definition of <b>%s</b> with <i>italic</i> & a loose ampersand"
             "<ol><li>First sense, long enough to wrap over more than one line of the panel.<li>Second sense.</ol>" % (n, w))
        if n == 0:
            d += "<p>A long entry, to test page turns in the panel. </p>" * 30
    else:
        d = "test entry %d\nA test definition of %s, 3 < 4 & 5 > 2.\nSecond line." % (n, w)
    d = d.encode()
    idx += w.encode() + b"\0" + struct.pack(">II", len(data), len(d))
    data += d
ifo = ("StarDict's dict ifo file\nversion=2.4.2\nbookname=XOReader test\nwordcount=%d\nidxfilesize=%d\n"
       "sametypesequence=%s\n" % (len(words), len(idx), "h" if kind == "html" else "m")).encode()
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "x4-backup", "drive.cmds")
with open(out, "a") as f:
    for name, content in (("test.ifo", ifo), ("test.idx", idx), ("test.dict", data)):
        f.write("CMD:TESTDICT %s\nSLEEP 0.3\n" % name)
        for i in range(0, len(content), 90):
            f.write("CMD:TESTDICT %s %s\nSLEEP 0.12\n" % (name, content[i:i + 90].hex()))
    f.write("CMD:DICT xo-test\nSLEEP 0.5\n")
