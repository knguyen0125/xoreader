#!/usr/bin/env python3
"""Compares the places of xo-panel --places with the XHTML of the book.

A place counts the characters of the body, with all white space, without
<style>, <script>, <title>, <head> and <rp>, as CrossPoint does
(lib/Epub/Epub/VisibleTextUtils.h). The text of the source at a word's place
must be the word.

    xo-panel --places BOOK.epub | tests/places.py BOOK.epub [--formulas]
"""
import posixpath
import sys
import unicodedata
import urllib.parse
import xml.etree.ElementTree as ET
import xml.parsers.expat as expat
import zipfile
from html.entities import name2codepoint

HIDDEN = {"head", "style", "script", "title", "rp"}


def body_text(data):
    out, state = [], {"body": False, "hidden": 0}
    p = expat.ParserCreate()
    p.UseForeignDTD(True)
    p.buffer_text = True

    def start(name, _):
        name = name.split(":")[-1].lower()
        if name == "body":
            state["body"] = True
        elif state["hidden"] or name in HIDDEN:
            state["hidden"] += 1

    def end(name):
        if name.split(":")[-1].lower() == "body":
            state["body"] = False
        elif state["hidden"]:
            state["hidden"] -= 1

    def chars(s):
        if state["body"] and not state["hidden"]:
            out.append(s)

    def other(s):  # an entity that expat does not know
        if s.startswith("&") and s.endswith(";") and s[1:-1] in name2codepoint:
            chars(chr(name2codepoint[s[1:-1]]))

    p.StartElementHandler, p.EndElementHandler, p.CharacterDataHandler = start, end, chars
    p.DefaultHandler = other
    p.Parse(data, True)
    return "".join(out)


def spine(z):
    ns = {"c": "urn:oasis:names:tc:opendocument:xmlns:container", "o": "http://www.idpf.org/2007/opf"}
    opf = ET.fromstring(z.read("META-INF/container.xml")).find(".//c:rootfile", ns).get("full-path")
    root = ET.fromstring(z.read(opf))
    items = {}
    for i in root.findall(".//o:manifest/o:item", ns):
        items.setdefault(i.get("id"), i.get("href"))  # the first one, as the engine, when a book uses a name twice
    base = posixpath.dirname(opf)
    return [posixpath.normpath(posixpath.join(base, urllib.parse.unquote(items[r.get("idref")])))
            for r in root.findall(".//o:spine/o:itemref", ns)]


FORMULAS = "--formulas" in sys.argv


def plain(s):
    if FORMULAS:  # white space between the elements of a formula is not shown, a hidden part has the sign ☒
        s = unicodedata.normalize("NFD", s.replace("−", "-"))
        s = "".join(c for c in s if not c.isspace() and c not in "☒^¯" and not unicodedata.combining(c))
    for hidden in "\u00ad\u2060\ufeff\u200b\u200c\u200d\u200e\u200f\ufe0e\ufe0f":
        s = s.replace(hidden, "")
    return unicodedata.normalize("NFKC", s).casefold()


def main():
    z = zipfile.ZipFile(sys.argv[1])
    files = spine(z)
    words = none = pages = 0
    bad, spaces, other = [], [], []
    texts = 0
    text, chapter, page, last = "", 0, 0, 0
    for line in sys.stdin:
        part = line.rstrip("\n").split(" ", 4)
        if part[0] == "C":
            chapter, last = int(part[1]), 0
            try:
                text = body_text(z.read(files[chapter]))
            except expat.ExpatError as e:
                text = None
                print(f"chapter {chapter}: not checked ({e})")
        elif part[0] == "P" and text is not None:
            page, start, first, back = (int(v) for v in part[1:5])
            pages += 1
            if start > first or start < last or back != page or (page == 0 and start != 0):
                bad.append(f"chapter {chapter} page {page}: start {start}, first {first}, before {last}, back {back}")
            last = start
        elif part[0] == "W" and text is not None:
            a, b, word = int(part[1]), int(part[2]), part[4]
            if a == b:
                none += 1
                continue
            words += 1
            source, shown = plain(text[a:b]), plain(word)
            # A word that the layout cut has a hyphen that is not in the source.
            if FORMULAS and source and shown and source[0] == shown[0] and source[-1] == shown[-1]:
                rest = iter(source)
                if all(c in rest for c in shown):
                    continue  # a hidden part of a formula stands inside the word
            if source != shown and not (part[3] == "1" and source == shown[:-1]):
                bad.append(f"chapter {chapter} page {page}: {a}-{b} {word!r}, source {text[a:b]!r}")
        elif part[0] == "T" and text is not None:
            source, shown = (" ".join(plain(s).split()) for s in (text[int(part[1]):int(part[2])], part[4]))
            texts += 1
            if source != shown:
                k = next((k for k, (x, y) in enumerate(zip(source, shown)) if x != y), min(len(source), len(shown)))
                if source.replace(" ", "") != shown.replace(" ", ""):
                    other.append(f"chapter {chapter} page {page}: {shown[max(0, k - 20):k + 15]!r}, source {source[max(0, k - 20):k + 15]!r}")
                else:
                    spaces.append(f"chapter {chapter} page {page}: {shown[max(0, k - 20):k + 15]!r}, source {source[max(0, k - 20):k + 15]!r}")
    for b in (spaces[:6] + other[:6]):
        print("  text: " + b)
    print(f"texts: {texts} pages, {len(spaces)} with other spaces, {len(other)} with other text")
    for b in bad[:12]:
        print("  " + b)
    print(f"places: {pages} pages, {words} words, {none} without a place, {len(bad)} wrong")
    # Some text differences stay: a break inside a long word, right-to-left
    # text, blocks with no white space between them in the source.
    return 1 if bad or words == 0 or len(spaces) > 5 or len(other) > 2 else 0


sys.exit(main())
