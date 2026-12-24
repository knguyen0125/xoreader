#!/usr/bin/env python3
"""Compares the words that the engine finds in Thai, Lao, Khmer and Myanmar with
ICU (Intl.Segmenter of Node): word_ends.py FAMILY_DIR...

The text: words of the list one after the other, with a word that is not in the
list now and then. Needs tests/indic/word_ends.cpp in build/xo/bin/indic-words.
"""
import json, os, random, re, subprocess, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import words  # noqa: E402
from scripts import TEXT  # noqa: E402

CODES = {"thai": "th", "lao": "lo", "khmer": "km", "myanmar": "my"}
JS = """const s=new Intl.Segmenter('%s',{granularity:'word'});const r=JSON.parse(require('fs').readFileSync(0,'utf8'));
console.log(JSON.stringify(r.map(t=>[...s.segment(t)].map(x=>x.index+x.segment.length).slice(0,-1))))"""
bad = 0
for family in sys.argv[1:]:
    name = os.path.basename(family.rstrip("/")).replace("NotoSerif", "").lower()
    script = words.LISTS[name][2]
    # Common words are short: long ones and rare ones only sometimes.
    R, every = random.Random(script), sorted(words.read(name))
    short = [w for w in every if len(w) <= 7]
    real = TEXT[name.capitalize()].split()
    lines = ["".join(real)] + ["".join(R.choice(real if R.random() < 0.5 else short if R.random() < 0.8 else every) for _ in range(R.choice([3, 8, 20])))[:240] for _ in range(1500)]
    first = words.LISTS[name][1]
    lines = [re.sub("[^%s-%s]" % (chr(first), chr(first + 0x7F)), "", x) for x in lines]
    ours = subprocess.run([os.path.join(ROOT, "build/xo/bin/indic-words"), family, str(script)], input="\n".join(lines).encode() + b"\n", capture_output=True).stdout.decode().split("\n")
    icu = json.loads(subprocess.run(["node", "-e", JS % CODES[name]], input=json.dumps(lines).encode(), capture_output=True).stdout)
    same = here = there = 0
    for a, b in zip(ours, icu):
        a, b = {int(x) for x in a.split() if x[0] != "~"}, set(b)
        same, here, there = same + len(a & b), here + len(a - b), there + len(b - a)
    part = 100 * same / max(1, same + here + there)
    print("   %s: %d word ends as in ICU, %d only here, %d only in ICU (%.1f %%)" % (name, same, here, there, part))
    bad += part < 85
sys.exit(1 if bad else 0)
