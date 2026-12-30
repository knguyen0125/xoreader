"""A book with Latin letters whose notes have other scripts: the font of a note is not
in use yet when the note opens.

    notes.py OUT.epub [N,N...]      only these notes, from 1
"""
import sys
import zipfile

HEAD = '<?xml version="1.0" encoding="utf-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en"><head><title>t</title></head><body>'
# Sentences of the author of this test, not of a book.
NOTES = ["The word is 百年, a hundred years.", "In the old text: 紅色的門，在海邊。", "This note has no other letters.", "他讀了《海邊》。",
         "A <span lang=\"ja\">赤い扉</span> door.", "A <span lang=\"ko\">빨간 문</span> door.", "A <span lang=\"th\">ประตูสีแดง</span> door.",
         "A <span lang=\"km\">ទ្វារក្រហម</span> door.", "A <span lang=\"hi\">लाल दरवाज़ा</span> door.", "A <span lang=\"he\">דלת אדומה</span> door.",
         "A <span lang=\"ar\">باب أحمر</span> door.", "A <span lang=\"ta\">சிவப்பு கதவு</span> door.", "Two in one: 紅色 ประตู ทวาร."]
if len(sys.argv) > 2:
    NOTES = [NOTES[int(n) - 1] for n in sys.argv[2].split(",")]
text = HEAD + "<h2>One</h2>" + "".join(
    f'<p>The lamp stood near the door of the house, and nobody asked why.<a epub:type="noteref" href="n.xhtml#n{i}">{i}</a></p>' for i in range(1, len(NOTES) + 1)) + "</body></html>"
notes = HEAD + '<section epub:type="endnotes"><ol>' + "".join(
    f'<li id="n{i}" epub:type="endnote"><p>{n}</p></li>' for i, n in enumerate(NOTES, 1)) + "</ol></section></body></html>"
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("mimetype", "application/epub+zip")
    z.writestr("META-INF/container.xml", '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    z.writestr("c.opf", '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="i">cjk-notes</dc:identifier><dc:title>Notes in Chinese</dc:title><dc:language>en</dc:language></metadata><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/><item id="n" href="n.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="a"/><itemref idref="n" linear="no"/></spine></package>')
    z.writestr("a.xhtml", text)
    z.writestr("n.xhtml", notes)
