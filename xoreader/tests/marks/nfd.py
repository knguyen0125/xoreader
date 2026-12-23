#!/usr/bin/env python3
"""Writes a copy of a book in which each letter with marks is a letter and separate marks (Unicode NFD).

    tests/marks/nfd.py IN.epub OUT.epub

The pages must be the same (test.sh). Only text changes, no tags. Prints how
many characters changed.
"""
import html, re, sys, unicodedata, zipfile

changed = 0


def apart(m):
    global changed
    text = m[0]
    if text.startswith(("<", "&")):
        # &eacute; is a letter too
        text = html.unescape(text) if re.fullmatch(r"&[A-Za-z]{2,8};", text) and len(html.unescape(text)) == 1 and html.unescape(text).isalpha() else text
        if text.startswith(("<", "&")):
            return text
    out = unicodedata.normalize("NFD", text)
    # Not the few characters that NFC changes too (the kelvin sign): these pages are different.
    if unicodedata.normalize("NFC", out) != text:
        return text
    changed += len(out) - len(text)
    return out


with zipfile.ZipFile(sys.argv[1]) as a, zipfile.ZipFile(sys.argv[2], "w") as b:
    for i in a.infolist():
        data = a.read(i)
        if i.filename.lower().endswith((".xhtml", ".html", ".htm")):
            text = data.decode("utf8", "surrogateescape")
            body = re.search(r"<body\b", text)
            at = body.start() if body else 0
            text = text[:at] + re.sub(r"(?s)<!--.*?-->|<style.*?</style>|<[^>]*>|&[^;\s]*;|.", apart, text[at:])
            data = text.encode("utf8", "surrogateescape")
        b.writestr(i, data)
print(changed)
