#!/usr/bin/env python3
"""Run fontconvert_sdcard.py with auto-hinted glyphs re-centred on their unhinted position.

Normal auto-hinting moves stems sideways onto the pixel grid, which evens stem widths but shifts
glyphs inside their (unhinted) advance by up to ~2 px, so spacing turns uneven ("nguyên" reads
"ngu yên"). This shifts each hinted bitmap by whole pixels so its ink centre matches the
unhinted ink centre. The bitmap itself is unchanged, so stems stay grid-aligned.

figures.py --recentre imports this; build.py runs figures.py.
"""
import runpy
import sys
from pathlib import Path

import freetype

INK = 64  # 8-bit coverage that becomes at least light grey (4-bit >= 4)
_load_glyph = freetype.Face.load_glyph


def _ink_centre(slot):
    bm = slot.bitmap
    buf, pitch = bm.buffer, abs(bm.pitch)
    cols = [c for c in range(bm.width) if any(buf[r * pitch + c] >= INK for r in range(bm.rows))]
    return slot.bitmap_left + (cols[0] + cols[-1]) / 2 if cols else None


def load_glyph(self, index, flags=freetype.FT_LOAD_RENDER):
    if not (flags & freetype.FT_LOAD_FORCE_AUTOHINT and flags & freetype.FT_LOAD_RENDER):
        return _load_glyph(self, index, flags)
    _load_glyph(self, index, (flags & ~freetype.FT_LOAD_FORCE_AUTOHINT) | freetype.FT_LOAD_NO_HINTING)
    target = _ink_centre(self.glyph)
    _load_glyph(self, index, flags)
    hinted = _ink_centre(self.glyph)
    if target is not None and hinted is not None:
        self.glyph._FT_GlyphSlot.contents.bitmap_left += round(target - hinted)


freetype.Face.load_glyph = load_glyph

if __name__ == "__main__":  # importing only installs the patch (figures.py --recentre)
    converter = Path(sys.argv[1]).resolve()
    sys.path.insert(0, str(converter.parent))  # for cpfont_version
    sys.argv = [str(converter)] + sys.argv[2:]
    runpy.run_path(str(converter), run_name="__main__")
