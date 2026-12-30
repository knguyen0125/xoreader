"""The forms of Chinese characters for each region and for vertical lines, against HarfBuzz.

    forms.py DUMP FONT        DUMP: the output of "ttf-dump FOLDER CACHE forms STYLE"
"""
import sys

import uharfbuzz as hb

REGIONS = {1: "ja", 2: "ko", 3: "zh-Hans", 4: "zh-Hant", 5: "zh-Hant-HK"}


def has_forms(cp):
    return 0x2010 <= cp <= 0xFFFF and (cp <= 0x2BFF or 0x2E80 <= cp <= 0x9FFF or cp >= 0xF900) and not 0xFB00 <= cp <= 0xFDFF


def main():
    have = {}
    for line in open(sys.argv[1]):
        _, region, upright, cp, glyph = line.split()
        have[int(region), int(upright), int(cp)] = int(glyph)
    blob = hb.Blob.from_file_path(sys.argv[2])
    face = hb.Face(blob)
    font = hb.Font(face)
    chars = [c for c in sorted(face.unicodes) if has_forms(c)]
    wrong = checked = forms = 0
    for region, language in REGIONS.items():
        for upright in (0, 1):
            for cp in chars:
                buf = hb.Buffer()
                buf.add_codepoints([cp])
                buf.script, buf.language, buf.direction = "Hani", language, "ttb" if upright else "ltr"
                # Only what the engine does: vertical lines have no other features here.
                off = {f: False for f in ("ccmp", "calt", "liga", "clig", "rlig", "vrt2", "kern", "vkrn")}
                hb.shape(font, buf, off)
                want = buf.glyph_infos[0].codepoint if len(buf.glyph_infos) == 1 else None
                normal = font.get_nominal_glyph(cp)
                got = have.get((region, upright, cp), normal)
                checked += 1
                forms += got != normal
                if want is not None and want != got:
                    wrong += 1
                    if wrong <= 8:
                        print(f"   {language}{' vertical' if upright else ''} U+{cp:04X}: {got}, HarfBuzz {want}, normal {normal}")
    print(f"   forms: {checked} characters and lines, {forms} other forms, wrong {wrong}")
    return 1 if wrong or not checked else 0


if __name__ == "__main__":
    sys.exit(main())
