#!/usr/bin/env python3
"""Word lists for scripts without spaces between words (Thai, Lao, Khmer, Myanmar).

    tools/words.py NAME OUT_FILE     one list
    tools/words.py all OUT_FOLDER    khmer.words, lao.words, myanmar.words, thai.words, LICENSE-words.txt

It packs a word list of ICU into a small file that the X4 reads as it is (xoreader/FILE-FORMATS.md,
"Word list"): a tree of letters, with equal parts stored once. The words in
fonts/words/NAME.txt are added: words that the list of ICU lacks.
"""
import hashlib, os, struct, sys, urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ICU = "https://raw.githubusercontent.com/unicode-org/icu/release-76-1/icu4c/source/data/brkitr/dictionaries/"
# name: file, first letter, number of the script (text/Indic.h), check sum of the file
LISTS = {
    "thai": ("thaidict.txt", 0x0E00, 10, "3166abde40c0f44ab91c28f5ce96d7d1472cb7882e1c0bda0a72f8f69dba4274"),
    "lao": ("laodict.txt", 0x0E80, 11, "3c876934a3fa81031d2333525eafaca6a7c9f842e3b98f18c38880420afb5d36"),
    "khmer": ("khmerdict.txt", 0x1780, 12, "87bee2d17cd5148aa36957eb05409eefc124de8ad519b81b789298ef3e60b5d9"),
    "myanmar": ("burmesedict.txt", 0x1000, 13, "61d8abc3d9102b2f9bf0c9f44db0d7ab89b18172d8cd26832e4c83174bd8673b"),
}
PART = 128 * 1024  # what the X4 can copy into one place of its flash
LAST, END, NEXT, LEAF = 0x80, 0x100, 0x200, 0x400


def read(name):
    file, first, _, check = LISTS[name]
    path = ROOT / "out" / "font-sources" / file
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        urllib.request.urlretrieve(ICU + file, str(path) + ".part")
        os.replace(str(path) + ".part", path)
    if hashlib.sha256(path.read_bytes()).hexdigest() != check:
        sys.exit("%s is not the file of ICU 76-1: delete it, and run this again" % path)
    found = set()
    lines = list(open(path, encoding="utf-8-sig"))
    own = ROOT / "fonts" / "words" / (name + ".txt")
    if own.exists():
        lines += open(own, encoding="utf-8-sig")
    for line in lines:
        word = line.split("\t")[0].strip().replace("\u200b", "")
        if word and not line.startswith("#") and len(word) <= 60 and all(0 <= ord(c) - first < 128 for c in word):
            found.add(word)
    return found


def pack(found, first):
    """The tree as 16-bit units. An edge: the letter (7 bits), LAST of its
    node, END of a word, NEXT: its node follows this one, LEAF: no node;
    else 5 more bits and the next unit are the place of its node."""
    sys.setrecursionlimit(10000)
    root = {}
    for word in found:
        node = root
        for c in word[:-1]:
            node = node.setdefault(ord(c) - first, [False, {}])[1]
        node.setdefault(ord(word[-1]) - first, [False, {}])[0] = True
    seen, nodes = {}, []

    def number(node):  # equal nodes have one number
        key = tuple((c, end, number(sub) if sub else -1) for c, (end, sub) in sorted(node.items()))
        if key not in seen:
            seen[key] = len(nodes)
            nodes.append(key)
        return seen[key]

    top = number(root)
    units, at, gaps = [], {}, []
    waiting = [top]
    while waiting:
        n = waiting.pop()
        while n >= 0 and n not in at:
            at[n] = len(units)
            edges = list(nodes[n])
            # The last edge goes to a node that has no place yet, when there is one.
            k = next((k for k, e in enumerate(edges) if e[2] >= 0 and e[2] not in at and e[2] != n), -1)
            if k >= 0:
                edges.append(edges.pop(k))
            follow = -1
            for i, (c, end, sub) in enumerate(edges):
                unit = c | (LAST if i + 1 == len(edges) else 0) | (END if end else 0)
                if sub < 0:
                    units.append(unit | LEAF)
                elif i + 1 == len(edges) and k >= 0:
                    units.append(unit | NEXT)
                    follow = sub
                else:
                    gaps.append((len(units), sub))
                    units += [unit, 0]
                    waiting.append(sub)
            n = follow
    for place, sub in gaps:
        target = at[sub]
        assert target < 1 << 21
        units[place] |= target >> 16 << 11
        units[place + 1] = target & 0xFFFF
    return units


def lookup(units, first, word):
    """As the engine does it. For the test here."""
    at = 0
    for i, c in enumerate(word):
        while True:
            u = units[at]
            far = not u & (NEXT | LEAF)
            if u & 0x7F == ord(c) - first:
                break
            if u & LAST:
                return False
            at += 2 if far else 1
        if i + 1 == len(word):
            return bool(u & END)
        if u & LEAF:
            return False
        at = at + 1 if u & NEXT else (u >> 11) << 16 | units[at + 1]


def make(name, file):
    _, first, script, _ = LISTS[name]
    found = read(name)
    units = pack(found, first)
    assert all(lookup(units, first, w) for w in found)
    data = struct.pack("<%dH" % len(units), *units)
    parts = [data[k:k + PART] for k in range(0, len(data), PART)]
    head = struct.pack("<4sHBBII", b"XOWL", 1, script, len(parts), len(data), max(map(len, found)))
    for part in parts:
        key = 2166136261
        for b in part:
            key = (key ^ b) * 16777619 & 0xFFFFFFFF
        head += struct.pack("<I", key | 1)
    Path(file).write_bytes(head.ljust(64, b"\0") + data)
    return "%s: %d words, %d KB in %d parts" % (os.path.basename(file), len(found), len(data) // 1024, len(parts))


if __name__ == "__main__":
    if sys.argv[1] != "all":
        print(make(sys.argv[1], sys.argv[2]))
        sys.exit()
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    notice = ["The word lists are made from the ones of ICU 76-1.\n\n", (ROOT / "fonts" / "words" / "LICENSE-unicode.txt").read_text(encoding="utf-8")]
    for name in sorted(LISTS):
        print("  ", make(name, out / (name + ".words")))
        source = open(ROOT / "out" / "font-sources" / LISTS[name][0], encoding="utf-8-sig")
        head = [line.lstrip() for line in source if line.lstrip().startswith("#")]
        notice += ["\n==== %s.words, from %s\n\n" % (name, LISTS[name][0]), *[h for h in head if "TODO" not in h]]
    (out / "LICENSE-words.txt").write_text("".join(notice), encoding="utf-8")
