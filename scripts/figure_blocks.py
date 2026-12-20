#!/usr/bin/env python3
"""XOReader: run crosspoint-reader's convert_smallcaps.py and also add figure
blocks to each .cpfont.

A .cpfont holds only glyphs that have a codepoint. Old-style figures and the
numerator and denominator figures of a font are reached through OpenType
features (onum, numr, dnom), so the normal build leaves them out. This script
maps them to Private Use codepoints, the same way convert_smallcaps.py maps
small caps to U+E800 + index:

    U+EB00 + d   old-style figure d (onum)
    U+EB10 + d   numerator figure d (numr)
    U+EB20 + d   denominator figure d (dnom)

The header flags get FIGURE_FLAG. A face without a feature gets no glyphs for
that range; the engine then keeps the normal digit (it checks coverage).
The block must stay in step with engine/FreeInkBook/include/text/FigureBlock.h.

Usage: figure_blocks.py <fonts dir with convert_smallcaps.py> [--recentre]
       <path/to/fontconvert_sdcard.py> [converter args...]
"""
import importlib.util
import os
import struct
import sys
from pathlib import Path

FIGURE_FLAG = 0x0004
RANGES = {0xEB00: "onum", 0xEB10: "numr", 0xEB20: "dnom"}
BLOCK_START, BLOCK_END = 0xEB00, 0xEB29
DIGITS = "0123456789"


def is_figure(cp):
    return isinstance(cp, int) and BLOCK_START <= cp <= BLOCK_END


def load_smallcaps(fonts_dir):
    sys.path.insert(0, str(fonts_dir))
    spec = importlib.util.spec_from_file_location("convert_smallcaps", Path(fonts_dir) / "convert_smallcaps.py")
    sc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(sc)  # installs its FreeType and fontTools patches
    return sc


def main():
    fonts_dir = Path(sys.argv[1]).resolve()
    args = sys.argv[2:]
    sc = load_smallcaps(fonts_dir)
    import freetype
    from fontTools.ttLib import TTFont

    maps = {}

    def figure_map(path):
        """Figure codepoint -> (glyph name, glyph id) for one font file."""
        if path is None:
            return {}
        key = os.path.abspath(os.fsdecode(path))
        if key not in maps:
            tt = TTFont(key, lazy=True)
            cmap = sc._tt_best_cmap(tt) or {}
            entries = {}
            for base, tag in RANGES.items():
                subs = sc.SmallCapMap._single_subs(tt, tag)
                for d, ch in enumerate(DIGITS):
                    name = cmap.get(ord(ch))
                    if name in subs:
                        entries[base + d] = (subs[name], tt.getGlyphID(subs[name]))
            tt.close()
            maps[key] = entries
            print(f"  [figures] {os.path.basename(key)}: {len(entries)} figure glyphs", file=sys.stderr)
        return maps[key]

    # FreeType: figure codepoints resolve to their glyphs.
    prev_index = freetype.Face.get_char_index

    def get_char_index(self, charcode):
        if not is_figure(charcode):
            return prev_index(self, charcode)
        entry = figure_map(getattr(self, "_sc_path", None)).get(charcode)
        return entry[1] if entry else 0

    freetype.Face.get_char_index = get_char_index

    # fontTools: ligature extraction and other cmap users see the block too.
    prev_cmap = TTFont.getBestCmap

    def best_cmap(self, *a, **kw):
        cmap = prev_cmap(self, *a, **kw)
        path = getattr(getattr(getattr(self, "reader", None), "file", None), "name", None)
        if cmap is None or not isinstance(path, str) or not os.path.exists(path):
            return cmap
        cmap = dict(cmap)
        cmap.update({cp: entry[0] for cp, entry in figure_map(path).items()})
        return cmap

    TTFont.getBestCmap = best_cmap

    recentre = bool(args) and args[0] == "--recentre"
    if recentre:
        import convert_recentred  # noqa: F401  (installs its load_glyph patch)
        args = args[1:]
    converter = Path(args[0]).resolve()
    sys.path.insert(0, str(converter.parent))
    spec = importlib.util.spec_from_file_location("fontconvert_sdcard", converter)
    conv = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(conv)
    sc.install(conv)

    prev_intervals = conv.resolve_intervals
    prev_kerning = conv.extract_kerning_fonttools
    prev_generate = conv.generate_cpfont_multistyle

    def resolve_intervals(preset_str):
        out = [(s, e) for s, e in prev_intervals(preset_str) if e < BLOCK_START or s > BLOCK_END]
        out.append((BLOCK_START, BLOCK_END))
        return sorted(out)

    def extract_kerning_fonttools(font_path, codepoints, ppem):
        # No kerning for figure glyphs: it would use kerning classes that small caps need.
        kern = prev_kerning(font_path, codepoints, ppem)
        return {k: v for k, v in kern.items() if not is_figure(k[0]) and not is_figure(k[1])}

    def generate_cpfont_multistyle(style_fonts, size, intervals, output_path, *a, **kw):
        total = prev_generate(style_fonts, size, intervals, output_path, *a, **kw)
        with open(output_path, "r+b") as f:
            f.seek(10)
            (flags,) = struct.unpack("<H", f.read(2))
            f.seek(10)
            f.write(struct.pack("<H", flags | FIGURE_FLAG))
        return total

    conv.resolve_intervals = resolve_intervals
    conv.extract_kerning_fonttools = extract_kerning_fonttools
    conv.generate_cpfont_multistyle = generate_cpfont_multistyle
    sys.argv = [str(converter)] + args[1:]
    conv.main()


if __name__ == "__main__":
    main()
