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

It also maps the ff, ffi and ffl ligatures (liga) to their standard
codepoints U+FB00, U+FB03 and U+FB04 when the font has the glyphs but no
codepoint for them (Bitter), so the converter's ligature pairs can use them.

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


LIGATURES = {0xFB00: ("f", "f"), 0xFB03: ("f", "f", "i"), 0xFB04: ("f", "f", "l")}


def is_figure(cp):
    return isinstance(cp, int) and BLOCK_START <= cp <= BLOCK_END


def is_extra(cp):
    return is_figure(cp) or (isinstance(cp, int) and cp in LIGATURES)


def liga_glyphs(tt, cmap):
    """Ligature codepoint -> glyph name, from GSUB liga, for ligatures without a codepoint."""
    out = {}
    if "GSUB" not in tt or not tt["GSUB"].table.FeatureList:
        return out
    gsub = tt["GSUB"].table
    want = {}
    for cp, chars in LIGATURES.items():
        if cp in cmap:
            continue
        names = [cmap.get(ord(c)) for c in chars]
        if all(names):
            want[tuple(names)] = cp
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag != "liga":
            continue
        for index in record.Feature.LookupListIndex:
            for sub in gsub.LookupList.Lookup[index].SubTable:
                sub = getattr(sub, "ExtSubTable", sub)
                for first, ligs in (getattr(sub, "ligatures", None) or {}).items():
                    for lig in ligs:
                        key = (first, *lig.Component)
                        if key in want:
                            out.setdefault(want[key], lig.LigGlyph)
    return out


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
            for cp, name in liga_glyphs(tt, cmap).items():
                entries[cp] = (name, tt.getGlyphID(name))
            tt.close()
            maps[key] = entries
            ligs = sum(1 for cp in entries if cp in LIGATURES)
            print(f"  [figures] {os.path.basename(key)}: {len(entries) - ligs} figure glyphs, {ligs} ligatures",
                  file=sys.stderr)
        return maps[key]

    # FreeType: figure codepoints resolve to their glyphs.
    prev_index = freetype.Face.get_char_index

    def get_char_index(self, charcode):
        if not is_extra(charcode):
            return prev_index(self, charcode)
        entry = figure_map(getattr(self, "_sc_path", None)).get(charcode)
        if entry is None and charcode in LIGATURES:
            return prev_index(self, charcode)  # the font has its own codepoint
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
        # The ff, ffi and ffl codepoints: add any that no interval covers.
        for cp in sorted(LIGATURES):
            if not any(s <= cp <= e for s, e in out):
                out.append((cp, cp))
        return sorted(out)

    def kernable(cp):
        # Kerning only where it matters for this family: Latin, Greek,
        # Cyrillic, Vietnamese, punctuation, ligatures and the private-use
        # blocks (small caps). CJK, kana, Hangul, Hebrew and emoji pairs
        # would push the class count past 255 (uint8), and the converter
        # then drops ALL kerning of the style (the CJK build had none).
        return (cp < 0x0530 or 0x1E00 <= cp <= 0x1FFF or 0x2000 <= cp <= 0x206F or
                0xFB00 <= cp <= 0xFB06 or 0xE000 <= cp <= 0xF8FF)

    def extract_kerning_fonttools(font_path, codepoints, ppem):
        # No kerning for figure glyphs: it would use kerning classes that small caps need.
        kern = prev_kerning(font_path, codepoints, ppem)
        return {k: v for k, v in kern.items()
                if not is_extra(k[0]) and not is_extra(k[1]) and kernable(k[0]) and kernable(k[1])}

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
