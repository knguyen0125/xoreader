#!/usr/bin/env python3
"""Font families for Thai, Lao, Khmer, Myanmar, Hebrew and Arabic: regular and bold,
with the shaping tables, the Latin letters of Noto Serif, and the word list of the
language (Hebrew and Arabic need none). Run it through scripts/build-indic-fonts.sh.

    build-sea-fonts.py OUT_DIR [thai lao khmer myanmar hebrew arabic]

It uses CrossPoint's converter (lib/EpdFont/scripts), and adds these scripts to
its list. The fonts have the SIL Open Font License, the word lists of ICU the
Unicode License.
"""
import os, struct, sys, urllib.request
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT.parent / "lib" / "EpdFont" / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
import shaping_blob  # noqa: E402
import words  # noqa: E402

NOTO = "https://raw.githubusercontent.com/notofonts/notofonts.github.io/5b8d3fe826672e27798b74bb5216d58eb9cb554a/fonts/"
SIZES = [8, 10, 12, 14, 16, 18, 20, 24]
FAMILY = {"arabic": "NotoNaskhArabic", "urdu": "NotoNastaliqUrdu"}  # others: NotoSerif and the name
NO_WORDS = ("hebrew", "arabic", "urdu")


class Script:
    def __init__(self, first, last, ot_tags, probe, more=()):
        self.ranges, self.ot_tags, self.probe = [(first, last), *more], ot_tags, probe
        self.first, self.last = first, last  # the converter asks for them

    def unicodes(self):
        return [cp for a, b in self.ranges for cp in range(a, b + 1)]


SCRIPTS = {
    "thai": Script(0x0E00, 0x0E7F, ("thai",), 0x0E01),
    "lao": Script(0x0E80, 0x0EFF, ("lao ",), 0x0E81),
    "khmer": Script(0x1780, 0x17FF, ("khmr",), 0x1780),
    "myanmar": Script(0x1000, 0x109F, ("mym2", "mymr"), 0x1000),
    "hebrew": Script(0x0590, 0x05FF, ("hebr",), 0x05D0, [(0xFB1D, 0xFB4F), (0x20AA, 0x20AA)]),
    "arabic": Script(0x0600, 0x06FF, ("arab",), 0x0627, [(0x0750, 0x077F), (0x0870, 0x08FF), (0xFB50, 0xFDFC), (0xFE70, 0xFEFC)]),  # not U+FDFD: a sentence as one letter, too wide for the file
    "urdu": Script(0x0600, 0x06FF, ("arab",), 0x0627, [(0x0750, 0x077F), (0x0870, 0x08FF), (0xFDF0, 0xFDFC)]),
}


def patch():
    """Makes the converter know the scripts. The X4 plans their shaping itself:
    the plans in the file (CPpl) are only for the Indic ones."""
    shaping_blob.SCRIPTS.update(SCRIPTS)
    plans = shaping_blob.compiled_plans
    shaping_blob.compiled_plans = lambda data, names: struct.pack(">HH", 1, 0) if set(names) & set(SCRIPTS) else plans(data, names)
    import fontconvert_sdcard as convert
    for name, s in SCRIPTS.items():
        convert.INTERVAL_PRESETS[name] = [*s.ranges, (0x200C, 0x200D), (0x25CC, 0x25CC)]
    return convert


def download(folder, path):
    file = folder / os.path.basename(path)
    if not file.exists():
        urllib.request.urlretrieve(NOTO + path, str(file) + ".part")
        os.replace(str(file) + ".part", file)
    return str(file)


def family_of(name):
    return FAMILY.get(name, "NotoSerif" + name.capitalize())


def build(job):
    name, size, out, regular, bold, latin, latin_bold = job
    convert = patch()
    family = family_of(name)
    sys.argv = ["convert", "--name", family, "--regular", regular, "--bold", bold, "--fallback-regular", latin, "--fallback-bold", latin_bold,
                "--intervals", name + (",cyrillic" if name in NO_WORDS else "") + ",latin-ext,punctuation,(0x02B0-0x02FF),(0x0300-0x036F),(0x2190-0x21FF)", "--sizes", str(size), "--output-dir", str(out / family)]
    os.makedirs(out / family, exist_ok=True)
    sys.stdout = sys.stderr = open(os.devnull, "w")
    convert.main()
    return "%s %d pt" % (family, size)


def main():
    out = Path(sys.argv[1]).resolve()
    names = sys.argv[2:] or list(SCRIPTS)
    sources = ROOT / "out" / "font-sources"
    sources.mkdir(parents=True, exist_ok=True)
    latin = [download(sources, "NotoSerif/hinted/ttf/NotoSerif-%s.ttf" % w) for w in ("Regular", "Bold")]
    jobs = []
    for name in names:
        f = family_of(name)
        own = [download(sources, "%s/hinted/ttf/%s-%s.ttf" % (f, f, w)) for w in ("Regular", "Bold")]
        jobs += [(name, size, out, *own, *latin) for size in SIZES]
    with ProcessPoolExecutor(6) as pool:
        for line in pool.map(build, jobs):
            print("  ", line)
    for name in names:
        if name in NO_WORDS:
            continue
        file = out / family_of(name) / (name + ".words")
        print("  ", words.make(name, file))


if __name__ == "__main__":
    main()
