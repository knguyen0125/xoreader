#!/usr/bin/env python3
# Common words on a page, with the normal distance between their letters: in each word,
# every small letter without an upper stroke must start on the same row of pixels.
#
#   words.py XO_RENDER WORK FOLDER [PT...]      default: 12 13 14 15 16 pt
#
# HarfBuzz gives the place of each letter in the word, the page gives its pixels.
import glob, html, os, subprocess, sys, zipfile
from collections import Counter
import uharfbuzz as hb
from PIL import Image

WORDS = """the of and to in is you that it he was for on are as with his they at be this have from or one had by word
but not what all were we when your can said there use an each which she do how their if will up other about out many then
them these so some her would make like him into time has look two more write go see number no way could people my than first
water been call who oil its now find long down day did get come made may part over new sound take only little work know place
year live me back give most very after thing our just name good sentence man think say great where help through much before
line right too mean old any same tell boy follow came want show also around form three small set put end does another well
large must big even such because turn here why ask went men read need land different home us move try kind hand picture again
change off play spell air away animal house point page letter mother answer found study still learn should world never error
mirror horror summer common moon noon error runner manner corner owner narrow arrow tomorrow sorrow murmur nurse course source
remember however river ever never over cover answer nervous universe reason season person prison person run ran rain
khong mua xuan nam moi con nguoi cua toi""".split()
LOW = set("acemnorsuvwxz")  # g, p, q and y have the same height, but fonts give them ears
WEIGHT = int(os.environ.get("WEIGHT", "400"))  # of the text, for a variable font
render, work, folder, *pts = sys.argv[1:]
os.makedirs(work, exist_ok=True)
book = work + "/words.epub"
with zipfile.ZipFile(book, "w") as z:
    z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>w</dc:title><dc:language>en</dc:language></metadata><manifest>'
               + "".join(f'<item id="c{i}" href="c{i}.xhtml" media-type="application/xhtml+xml"/>' for i in range(4)) + "</manifest><spine>" + "".join(f'<itemref idref="c{i}"/>' for i in range(4)) + "</spine></package>")
    for i, (a, b) in enumerate((("", ""), ("<i>", "</i>"), ("<b>", "</b>"), ("<b><i>", "</i></b>"))):
        z.writestr(f"c{i}.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title><style>p{margin:0 0 1em 0;text-indent:0;text-align:left}</style></head><body>'
                   + "".join(f"<p>{a}{html.escape(w)}{b}</p>" for w in WORDS) + "</body></html>")

files = {i: None for i in range(4)}
for f in sorted(glob.glob(folder + "/*.[to]tf")):
    n = os.path.basename(f)
    for i in range(4):
        if ("Italic" in n) == (i % 2 == 1) and ("[" in n or ("Bold" in n) == (i > 1)) and files[i] is None:
            files[i] = f


def letters(font, word):
    """Start and end of each letter, in units of the em."""
    b = hb.Buffer()
    b.add_str(word)
    b.guess_segment_properties()
    hb.shape(font, b)
    x, out = 0, []
    for info, pos in zip(b.glyph_infos, b.glyph_positions):
        out.append((info.cluster, x, x + pos.x_advance))
        x += pos.x_advance
    return out


words = bad = letters_seen = 0
wrong = Counter()
for pt in map(int, pts or ("12", "13", "14", "15", "16")):
    out = f"{work}/{pt}"
    env = {**os.environ, "XO_TTF_WEIGHT": str(WEIGHT), "XO_TTF_BOLD": "700"}
    subprocess.run([render, "--size", str(pt), "--no-hyphenate", "--cpfont", folder, "--out", out, "--cache", out + "-cache", book], capture_output=True, env=env)
    pages = sorted(os.path.join(r, n) for r, _, fs in os.walk(out) for n in fs if n.endswith(".png"))
    lines = []  # the picture of each word, in the sequence of the book
    for name in pages:
        im = Image.open(name).convert("L")
        w, h = im.size
        ink = im.point(lambda v: 255 if v < 128 else 0)
        # A word ends at a gap of 0.4 of the text size: the dot of an "i" is nearer.
        start = last = None
        for y in range(h + 40):
            row = y < h and ink.crop((0, y, w, y + 1)).getbbox() is not None
            if row:
                start = y if start is None else start
                last = y
            elif start is not None and y - last > pt * 0.8:
                lines.append(ink.crop((0, start, w, last + 1)))
                start = None
    if len(lines) != 4 * len(WORDS):
        print(f"     {pt} pt: {len(lines)} words on the pages, not {4 * len(WORDS)}")
        bad += 1
        continue
    for i in range(4):
        if files[i] is None:
            continue
        face = hb.Face(hb.Blob.from_file_path(files[i]))
        font = hb.Font(face)
        font.set_variations({"wght": 700 if i > 1 else WEIGHT})
        unit = pt * 150 / 72 / face.upem
        for k, word in enumerate(WORDS):
            im = lines[i * len(WORDS) + k]
            left = im.getbbox()[0]
            shaped = letters(font, word)
            clusters = [c for c, _, _ in shaped]
            tops = []
            for c, a, b in shaped:
                if word[c] not in LOW or clusters.count(c) > 1 or (c + 1 not in clusters and c + 1 < len(word)):
                    continue  # part of a ligature
                # One pixel less at each side, and nothing from a neighbour with an upper stroke.
                x0, x1 = left + round(a * unit) + 2, left + round(b * unit) - 2
                part = im.crop((x0, 0, x1, im.height))
                beside = word[max(0, c - 1):c + 2]
                if "f" in beside or (i % 2 == 1 and any(n in "dbhkltij" for n in beside)):
                    continue
                box = part.getbbox()
                if box:
                    tops.append((word[c], box[1]))
            if len(tops) < 2:
                continue
            words += 1
            letters_seen += len(tops)
            most = Counter(t for _, t in tops).most_common(1)[0][0]
            odd = [f"{c}{most - t:+d}" for c, t in tops if t != most]
            if odd:
                bad += 1
                wrong[f"{pt} pt {('regular', 'italic', 'bold', 'bold italic')[i]}: " + " ".join(odd) + f" in {word}"] += 1
if os.environ.get("V"):
    for k in list(wrong)[:int(os.environ["V"])]:
        print("     " + k)
print(f"   words: {os.path.basename(folder.rstrip('/'))}, {words} words with {letters_seen} letters, {bad} with a letter that is higher or lower")
sys.exit(1 if bad or not words else 0)
