#!/usr/bin/env python3
"""Run fontconvert_sdcard.py and add a small-caps glyph block to each .cpfont.

For every lowercase letter in engine/FreeInkBook/include/text/SmallCapsBlock.h (kLetters), the
face that supplies the letter also supplies its small capital at
PUA_BASE + index:

  * the font's own small cap, when GSUB 'smcp' maps the letter to one;
  * otherwise the capital, rasterized by FreeType at a smaller size (the
    font's own small-cap/capital height ratio, or DEFAULT_SCALE).

Kerning for the new codepoints comes from the font's GPOS (capital kerning
scaled for the synthesized ones). The header flags get HEADER_FLAG, so the
firmware knows the block is there.

figures.py runs this; build.py runs figures.py.
"""
import os
import re
import statistics
import struct
import sys
from pathlib import Path

import freetype
from fontTools.pens.boundsPen import BoundsPen
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
BLOCK_HEADER = HERE.parent / "engine" / "FreeInkBook" / "include" / "text" / "SmallCapsBlock.h"
DEFAULT_SCALE = 0.8  # small-cap height / capital height for fonts without small caps


def read_block_header():
    text = BLOCK_HEADER.read_text()
    base = int(re.search(r"PUA_BASE\s*=\s*(0x[0-9A-Fa-f]+)", text).group(1), 16)
    flag = int(re.search(r"HEADER_FLAG\s*=\s*(0x[0-9A-Fa-f]+)", text).group(1), 16)
    body = re.search(r"kLetters\[\]\s*=\s*\{(.*?)\};", text, re.S).group(1)
    letters = [int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", body)]
    assert letters == sorted(letters), "kLetters must be sorted"
    return base, flag, letters


PUA_BASE, HEADER_FLAG, LETTERS = read_block_header()
PUA_END = PUA_BASE + len(LETTERS) - 1


def _latin(cp):
    """A block codepoint whose letter is Latin (Vietnamese included)."""
    letter = LETTERS[cp - PUA_BASE]
    return letter < 0x250 or letter >= 0x1E00


# The class tables hold at most 255 classes per side, so small-cap kerning is
# reduced until it fits: first choice first. Steps are 4.4 fixed point.
KERN_ATTEMPTS = (
    ("small cap + small cap", lambda k: is_block(k[0]) and is_block(k[1]), 1),
    ("Latin small cap + Latin small cap", lambda k: all(is_block(c) and _latin(c) for c in k), 1),
    ("Latin small cap + Latin small cap", lambda k: all(is_block(c) and _latin(c) for c in k), 8),
)


def is_block(cp):
    return isinstance(cp, int) and PUA_BASE <= cp <= PUA_END


# --- Per-font small-cap map ------------------------------------------------

class SmallCapMap:
    """Block codepoint -> (glyph name, glyph id, scale or None) for one font file."""

    def __init__(self, path):
        tt = TTFont(path, lazy=True)
        cmap = _tt_best_cmap(tt) or {}  # the unpatched cmap
        smcp = self._single_subs(tt, "smcp")
        glyph_set = tt.getGlyphSet()

        def top(name):
            pen = BoundsPen(glyph_set)
            glyph_set[name].draw(pen)
            return pen.bounds[3] if pen.bounds else None

        real, synth = {}, {}
        for i, cp in enumerate(LETTERS):
            lower = cmap.get(cp)
            if not lower:
                continue  # the face that has the letter supplies its small cap
            if lower in smcp:
                real[PUA_BASE + i] = smcp[lower]
                continue
            upper = chr(cp).upper()
            if len(upper) == 1 and ord(upper) in cmap:
                synth[PUA_BASE + i] = cmap[ord(upper)]

        # The font's own proportion, measured on letters that have a real small cap.
        ratios = []
        for pua, sc in real.items():
            upper = chr(LETTERS[pua - PUA_BASE]).upper()
            cap = cmap.get(ord(upper)) if len(upper) == 1 else None
            if cap and LETTERS[pua - PUA_BASE] < 0x80:  # plain a-z: no marks in the bounds
                sc_top, cap_top = top(sc), top(cap)
                if sc_top and cap_top:
                    ratios.append(sc_top / cap_top)
        self.scale = statistics.median(ratios) if ratios else DEFAULT_SCALE

        self.entries = {}
        for pua, name in real.items():
            self.entries[pua] = (name, tt.getGlyphID(name), None)
        for pua, name in synth.items():
            self.entries[pua] = (name, tt.getGlyphID(name), self.scale)
        self.real_count, self.synth_count = len(real), len(synth)
        tt.close()

    @staticmethod
    def _single_subs(tt, tag):
        subs = {}
        if "GSUB" not in tt:
            return subs
        gsub = tt["GSUB"].table
        if not gsub.FeatureList:
            return subs
        for record in gsub.FeatureList.FeatureRecord:
            if record.FeatureTag != tag:
                continue
            for index in record.Feature.LookupListIndex:
                for sub in gsub.LookupList.Lookup[index].SubTable:
                    sub = getattr(sub, "ExtSubTable", sub)
                    for left, right in (getattr(sub, "mapping", None) or {}).items():
                        if isinstance(right, str):  # single substitution; a list is one-to-many
                            subs.setdefault(left, right)
        return subs


_maps = {}


def small_cap_map(path):
    if path is None:
        return None
    key = os.path.abspath(os.fsdecode(path))
    if key not in _maps:
        m = SmallCapMap(key)
        _maps[key] = m
        print(f"  [smallcaps] {os.path.basename(key)}: {m.real_count} real, {m.synth_count} synthesized "
              f"at {m.scale:.3f}", file=sys.stderr)
    return _maps[key]


# --- FreeType: block codepoints resolve to small-cap glyphs -----------------

_ft_init = freetype.Face.__init__
_ft_set_char_size = freetype.Face.set_char_size
_ft_get_char_index = freetype.Face.get_char_index


def _face_init(self, path_or_stream, *args, **kwargs):
    _ft_init(self, path_or_stream, *args, **kwargs)
    is_path = isinstance(path_or_stream, (str, bytes, os.PathLike))
    self._sc_path = path_or_stream if is_path else None
    self._sc_size = None
    self._sc_scaled = False


def _set_char_size(self, width=0, height=0, hres=72, vres=72):
    _ft_set_char_size(self, width, height, hres, vres)
    self._sc_size = (width, height, hres, vres)
    self._sc_scaled = False


def _get_char_index(self, charcode):
    # The converter loads each glyph right after looking up its index, so a
    # synthesized small cap switches the size here and the next lookup restores it.
    if getattr(self, "_sc_scaled", False):
        _ft_set_char_size(self, *self._sc_size)
        self._sc_scaled = False
    if not is_block(charcode):
        return _ft_get_char_index(self, charcode)
    m = small_cap_map(getattr(self, "_sc_path", None))
    entry = m.entries.get(charcode) if m else None
    if entry is None:
        return 0
    _, gid, scale = entry
    if scale is not None and self._sc_size:
        width, height, hres, vres = self._sc_size
        _ft_set_char_size(self, round(width * scale), round(height * scale), hres, vres)
        self._sc_scaled = True
    return gid


freetype.Face.__init__ = _face_init
freetype.Face.set_char_size = _set_char_size
freetype.Face.get_char_index = _get_char_index

# --- fontTools: kerning and ligature extraction see the block too -----------

_tt_best_cmap = TTFont.getBestCmap


def _best_cmap(self, *args, **kwargs):
    cmap = _tt_best_cmap(self, *args, **kwargs)
    path = getattr(getattr(self, "reader", None), "file", None)
    path = getattr(path, "name", None)
    if cmap is None or not isinstance(path, str) or not os.path.exists(path):
        return cmap
    m = small_cap_map(path)
    cmap = {cp: name for cp, name in cmap.items() if not is_block(cp)}
    cmap.update({pua: entry[0] for pua, entry in m.entries.items()})
    return cmap


TTFont.getBestCmap = _best_cmap


# --- Converter hooks ----------------------------------------------------------

def install(conv):
    orig_resolve_intervals = conv.resolve_intervals
    orig_extract_kerning = conv.extract_kerning_fonttools
    orig_derive_classes = conv.derive_kern_classes
    orig_generate = conv.generate_cpfont_multistyle

    def resolve_intervals(preset_str):
        # Drop any requested range inside the block, then add the block itself.
        out = []
        for start, end in orig_resolve_intervals(preset_str):
            if end < PUA_BASE or start > PUA_END:
                out.append((start, end))
                continue
            if start < PUA_BASE:
                out.append((start, PUA_BASE - 1))
            if end > PUA_END:
                out.append((PUA_END + 1, end))
        out.append((PUA_BASE, PUA_END))
        return sorted(out)

    def extract_kerning_fonttools(font_path, codepoints, ppem):
        kern = orig_extract_kerning(font_path, codepoints, ppem)
        m = small_cap_map(font_path)
        for (left, right), value in list(kern.items()):
            scaled = [cp for cp in (left, right) if cp in m.entries and m.entries[cp][2] is not None]
            if scaled:
                value = max(-128, min(127, round(value * m.entries[scaled[0]][2])))
                if value:
                    kern[(left, right)] = value
                else:
                    del kern[(left, right)]
        return kern

    def derive_kern_classes(kern_map):
        # The class tables hold at most 255 classes per side. Small caps add many
        # new profiles, so keep the pairs that matter inside a small-caps run and
        # round them more coarsely until everything fits.
        base = {k: v for k, v in kern_map.items() if not is_block(k[0]) and not is_block(k[1])}
        block = {k: v for k, v in kern_map.items() if k not in base}
        for label, keep, step in KERN_ATTEMPTS:
            pairs = dict(base)
            for k, v in block.items():
                if keep(k):
                    v = round(v / step) * step
                    if v:
                        pairs[k] = max(-128, min(127, v))
            result = orig_derive_classes(pairs)
            if result[3] or not pairs:
                print(f"  [smallcaps] small-cap kerning: {label}, {len(pairs) - len(base)} of {len(block)} pairs, "
                      f"step 1/{16 // step} px", file=sys.stderr)
                return result
        print("  [smallcaps] WARNING: kerning classes overflowed; dropping small-cap kerning", file=sys.stderr)
        return orig_derive_classes(base)

    def generate_cpfont_multistyle(style_fonts, size, intervals, output_path, *args, **kwargs):
        total = orig_generate(style_fonts, size, intervals, output_path, *args, **kwargs)
        with open(output_path, "r+b") as f:
            f.seek(10)
            (flags,) = struct.unpack("<H", f.read(2))
            f.seek(10)
            f.write(struct.pack("<H", flags | HEADER_FLAG))
        return total

    conv.resolve_intervals = resolve_intervals
    conv.extract_kerning_fonttools = extract_kerning_fonttools
    conv.derive_kern_classes = derive_kern_classes
    conv.generate_cpfont_multistyle = generate_cpfont_multistyle
