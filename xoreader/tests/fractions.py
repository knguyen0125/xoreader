#!/usr/bin/env python3
"""Fractions must not remove the text before them, and must not move the places.

    tests/fractions.py [FOLDER WITH xo-panel]

A number at the end of a paragraph, and a fraction in the next one at the same
offset, once deleted the words before the fraction.
"""
import os, re, subprocess, sys, tempfile, zipfile

root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
bin_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "xo", "bin")
body = ""
for number in ("1⁄2", "13⁄16", "7", "1895", "x 1⁄2 1⁄3"):
    for n in range(0, 24):
        # Letters only: another number in the text would hide the fault.
        body += "<p>%s</p>\n<p>%s 3⁄4 cup</p>\n<p>1⁄2 <b>end</b></p>\n" % (number, "abcdefghijklmnopqrstuvwxyz"[:n % 8 + 1] + " no" * (n // 3))
with tempfile.TemporaryDirectory() as d:
    book = os.path.join(d, "f.epub")
    with zipfile.ZipFile(book, "w") as z:
        z.writestr("META-INF/container.xml", '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile '
                   'full-path="p.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr("p.opf", '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>F</dc:title>'
                   '<dc:language>en</dc:language></metadata><manifest><item id="c" href="c.xhtml" media-type="application/xhtml+xml"/></manifest>'
                   '<spine><itemref idref="c"/></spine></package>')
        z.writestr("c.xhtml", '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>t</title></head><body>%s</body></html>' % body)
    out = subprocess.run([os.path.join(bin_dir, "xo-panel"), "--cpfont", os.path.join(root, "out", "fonts", "XO-Bitter"), "--places", "--out", d, book],
                         capture_output=True).stdout
    # (A slash stands between two words.) The complete text, not only the words: a part of a line can be missing.
    shown = "".join(re.findall(r"^W \d+ \d+ \d (.*)$", out.decode("utf8", "replace"), re.M))
    lines = [re.sub(r"<[^>]*>|\s|⁄", "", line) for line in body.split("\n") if line]
    lost, at = [], 0
    for line in lines:
        if shown.startswith(line, at):
            at += len(line)
        else:
            lost.append(line)
            at = max(shown.find("cup", at) + 3, at) if line.endswith("cup") else at + len(line)
    places = subprocess.run([sys.executable, "-I", os.path.join(root, "tests", "places.py"), book], input=out, capture_output=True).stdout.decode()
wrong = re.search(r"(\d+) wrong", places)
print("   fractions: %d paragraphs, %d without all their text%s, %s places wrong" % (len(lines), len(lost), " (first: %s)" % lost[0] if lost else "", wrong[1] if wrong else "?"))
sys.exit(1 if lost or wrong is None or wrong[1] != "0" else 0)
