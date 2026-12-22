#!/usr/bin/env python3
"""Rewrites PNG files in place with maximum zlib compression (same pixels).

xo-render writes stored (uncompressed) PNGs, about 385 KB per page; the
reference pages in tests/golden only need to be viewable, so they are kept
small (about 10-20 KB). Usage: png_recompress.py FILE...
"""
import struct
import sys
import zlib


def chunks(data):
    pos = 8
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        yield kind, data[pos + 8:pos + 8 + length]
        pos += 12 + length


def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


for path in sys.argv[1:]:
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        continue
    parts = list(chunks(data))
    raw = zlib.decompress(b"".join(body for kind, body in parts if kind == b"IDAT"))
    out = [data[:8]]
    wrote_idat = False
    for kind, body in parts:
        if kind == b"IDAT":
            if not wrote_idat:
                out.append(chunk(b"IDAT", zlib.compress(raw, 9)))
                wrote_idat = True
            continue
        out.append(chunk(kind, body))
    open(path, "wb").write(b"".join(out))
