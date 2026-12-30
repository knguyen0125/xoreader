"""The names of all font files of Google Fonts, against what Google says about each file.

    google-names.py REPO NAMES      REPO: a clone of github.com/google/fonts, NAMES: the program of names.cpp
"""
import glob
import os
import re
import subprocess
import sys

# The names of these files do not say what they are. A reader can give them another name.
KNOWN = {"IMFeENit28P.ttf", "IMFeGPit28P.ttf", "IMFeFCit28P.ttf", "IMFePIit28P.ttf", "Molle-Regular.ttf", "Miama-Regular.ttf",
         "ShadowsIntoLight.ttf", "NotoSansOldItalic-Regular.ttf"}
repo, program = sys.argv[1:3]
want = []
for meta in glob.glob(repo + "/*/*/METADATA.pb"):
    for block in re.findall(r"^fonts \{(.*?)^\}", open(meta, encoding="utf8").read(), re.M | re.S):
        get = lambda k: re.search(rf'^\s*{k}: "?([^"\n]*)"?', block, re.M)
        name = get("filename")[1]
        if os.path.exists(os.path.join(os.path.dirname(meta), name)):
            want.append((name, get("style")[1] == "italic", int(get("weight")[1]), os.path.basename(os.path.dirname(meta))))
out = subprocess.run([program, "-"], input="\n".join(w[0] for w in want) + "\n", capture_output=True, text=True).stdout.splitlines()
wrong, families = [], {}
for (name, italic, weight, folder), line in zip(want, out):
    _, family, style, said = line.rsplit("|", 3)
    style, said = int(style), int(said)
    families.setdefault(folder, set()).add(family)
    # A variable font has its range in the brackets: the name says no weight.
    if bool(style & 2) != italic or ("[" not in name and said != weight):
        wrong.append((name, "italic" if italic else "normal", weight, style, said))
split = [(k, sorted(v)) for k, v in families.items() if len(v) > 1]
new = [w for w in wrong if w[0] not in KNOWN]
print(f"   names of Google Fonts: {len(want)} files, {len(wrong)} wrong ({len(new)} not known), {len(split)} families in more than one part")
for w in new[:40]:
    print("     ", *w)
for s in split[:15]:
    print("     ", *s)
sys.exit(bool(new) or not want)
