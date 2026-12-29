#!/usr/bin/env python3
"""The filters for the shaper (CPac) in the index of a TTF font, against the ones
of CrossPoint's converter for the same font: filters.py INDEX_SHAPE_PROGRAM FAMILY...
"""
import glob, os, re, struct, subprocess, sys, tempfile
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(ROOT, "../lib/EpdFont/scripts"))
import shaping_blob

bad = n = 0
for family in sys.argv[2:]:
    with tempfile.TemporaryDirectory() as d:
        subprocess.run([sys.argv[1], family, "29", "0"], input=b"", env={**os.environ, "XO_TTF_CACHE": d}, capture_output=True)
        found = {}
        for f in glob.glob(d + "/*index.bin"):
            data = open(f, "rb").read()
            for m in re.finditer(rb"\x00\x01\x00\x00\x00[\x05-\x0a]\x00{6}CPac\x00{4}(....)(....)", data, re.S):
                at, length = struct.unpack(">II", m[1] + m[2])
                found[data[m.start() + at:m.start() + at + length]] = 1
        want = [shaping_blob.lookup_filters(open(f, "rb").read()) for f in sorted(glob.glob(family + "/*.ttf")) if "Fallback" not in f]
        ok = bool(found) and all(w in found for w in want)
        n += len(want)
        bad += not ok
        if not ok: print("   %s: other filters (%d parts, %s bytes; wanted %s)" % (os.path.basename(family), len(found), [len(f) for f in found], [len(w) for w in want]))
print("   filters of %d fonts: %d families are wrong" % (n, bad))
sys.exit(1 if bad else 0)
