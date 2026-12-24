#!/usr/bin/env python3
"""XOReader: stores the line-break classes of U+0000-U+FFFF in 14 KB instead of 64.

    pack_linebreak.py linebreakdata.c

libunibreak has one byte for each character. Equal parts of 64 characters are
stored once here. It changes the file of libunibreak in place, one time."""
import re, sys

N = 64
path = sys.argv[1]
text = open(path).read()
start = text.index("const char lb_prop_bmp[] = {")
table = text[text.index("{", start) + 1:text.index("};", start)]
classes = [c.strip() for c in re.sub(r"/\*.*?\*/", "", table, flags=re.S).split(",") if c.strip()]
assert len(classes) == 65536
parts = {}
index = [parts.setdefault(tuple(classes[k:k + N]), len(parts)) for k in range(0, 65536, N)]
assert len(parts) <= 256
back = [c for p in index for c in list(parts)[p]] if len(parts) < 300 else None
assert back == classes
out = "/* XOReader: made by tools/pack_linebreak.py. The class of ch is\n   lb_prop_bmp_parts[lb_prop_bmp_index[ch / %d] * %d + ch %% %d]. */\n" % (N, N, N)
out += "const unsigned char lb_prop_bmp_index[] = {\n" + "".join("\t%s,\n" % ", ".join(map(str, index[k:k + 16])) for k in range(0, len(index), 16)) + "};\n"
out += "const char lb_prop_bmp_parts[] = {\n" + "".join("\t%s,\n" % ", ".join(p[k:k + 8]) for p in parts for k in range(0, N, 8)) + "};\n"
open(path, "w").write(text[:start] + out + text[text.index("};", start) + 3:])
print("%d parts, %d bytes" % (len(parts), len(parts) * N + len(index)))
