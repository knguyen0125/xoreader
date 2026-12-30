#!/usr/bin/env python3
"""The content of the pre-release with fonts and word lists, for the X4 and for people.

    out/font-venv/bin/python scripts/build-font-release.py [OUT_FOLDER]      default: out/font-release

It makes, from the sources in out/font-sources (each one has a check sum in the font
builder or here):

    <file of a font>       a TTF or OTF file for each style, with the letters that it had
    <language>.words       the word lists (tools/words.py)
    manifest.json          families, files, sizes, check sums, and which script each is for
    LICENSES.txt           the licenses of all of them

    card/                  the same files as they lie on the card: fonts/<family>/..., fonts/words/...

The upload is a pre-release on GitHub, for example with the tag fonts-1: the X4 looks for
firmware only in releases/latest, and that never is a pre-release.
"""
import hashlib, json, os, shutil, subprocess, sys
from pathlib import Path

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "out" / "font-sources"
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tools"))
import words  # noqa: E402

VERSION = 1
MORE = ROOT.parent / "lib" / "EpdFont" / "scripts" / "downloaded_fonts"  # scripts/build-indic-fonts.sh downloads these


def script(name, *kinds, words=None):
    return dict(name=name, kinds=list(kinds), words=words, files={"Regular": name + "-Regular.ttf", "Bold": name + "-Bold.ttf"})


FAMILIES = [
    dict(name="Bitter", kinds=[], files={"Regular": "bitter.ttf", "Italic": "bitter-italic.ttf"}),
    dict(name="NotoSerif", kinds=["other"], files={"Regular": "noto-serif.ttf", "Italic": "noto-serif-italic.ttf"}, axes={"wdth": 100}),
    dict(name="LXGWWenKai", kinds=["chinese", "japanese"], files={"Regular": "wenkai-regular.ttf", "Bold": "wenkai-medium.ttf"}),
    dict(name="NotoSansCJK", kinds=["chinese", "japanese", "korean"], files={"Regular": "NotoSansCJKtc-Regular.otf", "Bold": "NotoSansCJKtc-Bold.otf"}),
    dict(name="NotoSerifCJK", kinds=["chinese", "japanese", "korean"], files={"Regular": "NotoSerifCJKtc-Medium.otf", "Bold": "NotoSerifCJKtc-Bold.otf"}),
    script("NotoNaskhArabic", "arabic"), script("NotoNastaliqUrdu", "arabic"), script("NotoSerifHebrew", "hebrew"),
    script("NotoSerifThai", "thai", words="thai"), script("NotoSerifLao", "lao", words="lao"),
    script("NotoSerifKhmer", "khmer", words="khmer"), script("NotoSerifMyanmar", "myanmar", words="myanmar"),
    *[script("NotoSerif" + n, n.lower()) for n in ("Devanagari", "Bengali", "Gurmukhi", "Gujarati", "Oriya", "Tamil", "Telugu", "Kannada", "Malayalam", "Sinhala")],
    script("NotoSansDevanagari", "devanagari"), script("NotoSansTamil", "tamil"),
]


def source(name):
    if (SRC / name).exists():
        return SRC / name
    found = sorted(MORE.glob("*/*/" + name))
    if not found:
        sys.exit("no %s: the font builder (fonts/build.sh) or scripts/build-indic-fonts.sh downloads it" % name)
    return found[0]


def entry(path):
    data = path.read_bytes()
    return dict(name=path.name, bytes=len(data), sha256=hashlib.sha256(data).hexdigest())


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "out" / "font-release").resolve()
    out.mkdir(parents=True, exist_ok=True)
    card = out / "card" / "fonts"
    notices, manifest = {}, dict(version=VERSION, families=[], words=[])
    for f in FAMILIES:
        files = []
        for style, name in f["files"].items():
            src = source(name)
            to = out / (f["name"] + "-" + style + src.suffix)
            if not to.exists() or to.stat().st_mtime < src.stat().st_mtime:
                if f.get("axes"):  # without the axis for the width, which the X4 does not use
                    font = instancer.instantiateVariableFont(TTFont(src, recalcTimestamp=False), f["axes"])
                    font.save(to)
                else:
                    shutil.copyfile(src, to)
            files.append(entry(to))
            names = TTFont(to, lazy=True)["name"]
            notices.setdefault(names.getDebugName(0) or "", []).append(to.name)
            (card / f["name"]).mkdir(parents=True, exist_ok=True)
            link = card / f["name"] / to.name
            link.unlink(missing_ok=True)
            os.link(to, link)
        manifest["families"].append(dict(name=f["name"], scripts=f["kinds"], words=[f["words"] + ".words"] if f.get("words") else [], files=files))
        print("   %-20s %6.1f MB" % (f["name"], sum(x["bytes"] for x in files) / 1e6))
    (card / "words").mkdir(parents=True, exist_ok=True)
    for name in sorted(words.LISTS):
        words.make(name, out / (name + ".words"))
        manifest["words"].append(entry(out / (name + ".words")) | dict(script=name))
        link = card / "words" / (name + ".words")
        link.unlink(missing_ok=True)
        os.link(out / (name + ".words"), link)
    subprocess.run([sys.executable, str(ROOT / "tools" / "words.py"), "all", str(out / ".words")], check=True, stdout=subprocess.DEVNULL)
    text = ["Fonts\n=====\n\nThese fonts have the SIL Open Font License 1.1. Its text is below.\n\n"]
    text += ["%s\n    %s\n\n" % (", ".join(files), notice.strip()) for notice, files in sorted(notices.items())]
    text += [(ROOT / "fonts" / "builtin" / "OFL.txt").read_text(encoding="utf-8"), "\n\nWord lists\n==========\n\n", (out / ".words" / "LICENSE-words.txt").read_text(encoding="utf-8")]
    (out / "LICENSES.txt").write_text("".join(text), encoding="utf-8")
    shutil.rmtree(out / ".words")
    (out / "manifest.json").write_text(json.dumps(manifest, indent=1) + "\n")
    total = sum(p.stat().st_size for p in out.iterdir() if p.is_file())
    print("   %d files, %.0f MB in %s" % (sum(p.is_file() for p in out.iterdir()), total / 1e6, out))


if __name__ == "__main__":
    main()
