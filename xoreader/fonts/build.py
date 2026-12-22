#!/usr/bin/env python3
"""Builds the .cpfont families of XOReader. Run it through build.sh.

  fonts/build.sh                      every family without CJK
  fonts/build.sh XO-Bitter-CJK        one family of families.toml
  fonts/build.sh --sizes 14 XO-Bitter only some sizes
  fonts/build.sh --list
  fonts/build.sh --name MyFont --regular a.ttf [--bold b.ttf] [--italic c.ttf]
                 [--bolditalic d.ttf] [--cjk] [--darken] [--recentre]
                                      a family from any TTF or OTF files

Output: out/fonts/<family>/<family>_<pt>.cpfont. Copy the folder <family> to
/fonts on the SD card. Files that exist are not built again.
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys
import tomllib
import urllib.request
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "out" / "fonts"
SOURCES = HERE.parent / "out" / "font-sources"  # downloads and the fonts made from them
CONVERTER = HERE / "converter" / "fontconvert_sdcard.py"
STYLES = ("regular", "bold", "italic", "bolditalic")

# greek: polytonic Greek (U+1F00-1FFF); 0x2100-0x214F: letterlike symbols.
INTERVALS = "reading,default,vietnamese,greek,0x2100-0x214F"
CJK_INTERVALS = INTERVALS + ",cjk-sc,cjk-tc,cjk-jp,hangul,hebrew,emoji"

CONFIG = tomllib.loads((HERE / "families.toml").read_text(encoding="utf-8"))


def fetch(name: str, url: str, sha256: str) -> Path:
    """The file from the cache, or downloaded; always with the right content."""
    dest = SOURCES / name
    if not dest.exists():
        print(f"  download {name}", flush=True)
        dest.parent.mkdir(parents=True, exist_ok=True)
        part = dest.with_suffix(dest.suffix + ".part")
        urllib.request.urlretrieve(url, part)
        part.rename(dest)
    got = hashlib.sha256(dest.read_bytes()).hexdigest()
    if got != sha256:
        raise SystemExit(f"{dest}: wrong content (SHA-256 {got}, expected {sha256}). Delete the file and try again.")
    return dest


def source(name: str) -> Path:
    s = CONFIG["sources"][name]
    return fetch(name + ".ttf", s["url"], s["sha256"])


def fallback(name: str) -> Path:
    f = CONFIG["fallbacks"]
    return fetch(name, f["base"] + name, f["sha256"][name])


def static(spec: dict) -> Path:
    """The font file for a style: a source, with the axes of a variable font fixed."""
    path = source(spec["source"])
    axes = spec.get("axes")
    if not axes:
        return path
    dest = SOURCES / f"{spec['source']}-{'-'.join(f'{k}{v}' for k, v in sorted(axes.items()))}.ttf"
    if not dest.exists():
        from fontTools.ttLib import TTFont
        from fontTools.varLib.instancer import instantiateVariableFont

        font = TTFont(path)
        limits = {a.axisTag: a.defaultValue for a in font["fvar"].axes}
        unknown = set(axes) - set(limits)
        if unknown:
            raise SystemExit(f"{spec['source']} has no axis {', '.join(sorted(unknown))}")
        instantiateVariableFont(font, {**limits, **axes}, inplace=True)
        save(font, dest)
    return dest


def save(font, dest: Path) -> None:
    part = dest.with_suffix(".part")
    font.save(part)
    part.rename(dest)


def cjk_only(name: str) -> Path:
    """A font cut to the Chinese ranges, so that it supplies nothing else."""
    dest = SOURCES / f"{name}-cjk.ttf"
    if not dest.exists():
        sys.path.insert(0, str(CONVERTER.parent))
        from fontconvert_sdcard import INTERVAL_PRESETS
        from fontTools import subset

        ranges = INTERVAL_PRESETS["cjk-sc"] + INTERVAL_PRESETS["cjk-tc"]
        part = dest.with_suffix(".part")
        subset.main([str(source(name)), "--unicodes=" + ",".join(f"U+{s:04X}-{e:04X}" for s, e in ranges),
                     f"--output-file={part}", "--no-hinting", "--notdef-outline"])
        part.rename(dest)
    return dest


def gap_font(style: str, cjk: bool) -> Path:
    """The font that fills the gaps of a family in this style."""
    spec = CONFIG["gap"][style]
    serif = static(spec)
    if not cjk:
        return serif
    dest = SOURCES / f"{serif.stem}+{spec['cjk']}.ttf"
    if not dest.exists():
        from fontTools import merge

        merger = merge.Merger(options=merge.Options(drop_tables=["vhea", "vmtx", "STAT", "DSIG"]))
        save(merger.merge([str(serif), str(cjk_only(spec["cjk"]))]), dest)
    return dest


def family(name: str) -> dict:
    fam = CONFIG["families"][name]
    return {**family(fam["like"]), **fam} if "like" in fam else dict(fam)


def command(name: str, fam: dict, size: int) -> list[str]:
    cjk = fam.get("cjk", False)
    cmd = [sys.executable, str(HERE / "figures.py")]
    if fam.get("recentre"):
        cmd.append("--recentre")
    cmd += [str(CONVERTER), "--name", name, "--size", str(size), "--intervals", CJK_INTERVALS if cjk else INTERVALS,
            "--force-autohint", "--output-dir", str(OUT / name)]
    if fam.get("darken"):
        cmd.append("--darken-aa")
    for style in STYLES:
        if style in fam:
            path = fam[style] if isinstance(fam[style], Path) else static(fam[style])
            cmd += [f"--{style}", str(path), f"--fallback-{style}", str(gap_font(style, cjk))]
    for f in CONFIG["fallbacks"]["cjk" if cjk else "latin"]:
        cmd += ["--default-fallback-font", str(fallback(f))]
    return cmd


def build(name: str, size: int, cmd: list[str]) -> bool:
    out = OUT / name / f"{name}_{size}.cpfont"
    log = OUT / name / f"build_{size}.log"
    with open(log, "w", encoding="utf-8") as f:
        ok = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT).returncode == 0 and out.exists()
    if not ok:
        out.unlink(missing_ok=True)
        print(f"  FAILED {name} {size} pt: see {log}", file=sys.stderr, flush=True)
    else:
        print(f"  {name} {size} pt: {out.stat().st_size / 1e6:.1f} MB", flush=True)
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("families", nargs="*")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--sizes", help="point sizes, for example 12,14,16")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    ap.add_argument("--name", help="the name of a family from your own files")
    for style in STYLES:
        ap.add_argument(f"--{style}", type=Path)
    for flag in ("cjk", "darken", "recentre"):
        ap.add_argument(f"--{flag}", action="store_true")
    args = ap.parse_args()

    if args.list:
        for name in CONFIG["families"]:
            print(f"{name:20s} {family(name)['description']}")
        return 0
    if args.name:
        # The reader takes the family from the folder name, 31 characters at most.
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9-]{0,30}", args.name):
            ap.error("--name: use letters, digits and '-', 31 characters at most")
        if args.regular is None or args.families:
            ap.error("--name needs --regular, and no family of families.toml")
        fam = {s: getattr(args, s).resolve() for s in STYLES if getattr(args, s)}
        missing = [str(p) for p in fam.values() if not p.is_file()]
        if missing:
            ap.error("no such file: " + ", ".join(missing))
        fam.update(cjk=args.cjk, darken=args.darken, recentre=args.recentre)
        chosen = {args.name: fam}
    else:
        unknown = [f for f in args.families if f not in CONFIG["families"]]
        if unknown:
            ap.error(f"unknown family {', '.join(unknown)} (see --list)")
        names = args.families or [n for n in CONFIG["families"] if not family(n).get("cjk")]
        chosen = {n: family(n) for n in names}

    sizes = [int(s) for s in args.sizes.split(",")] if args.sizes else CONFIG["sizes"]
    jobs = []
    for name, fam in chosen.items():
        (OUT / name).mkdir(parents=True, exist_ok=True)
        todo = [s for s in sizes if not (OUT / name / f"{name}_{s}.cpfont").exists()]
        print(f"{name}: {len(todo)} of {len(sizes)} sizes to build", flush=True)
        jobs += [(name, s, command(name, fam, s)) for s in todo]
    jobs.sort(key=lambda j: -j[1])  # the largest first: they take the most time
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        ok = [f.result() for f in as_completed([pool.submit(build, *j) for j in jobs])]
    return 0 if all(ok) else 1


if __name__ == "__main__":
    sys.exit(main())
