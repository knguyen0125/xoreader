"""A copy of a book with another language, to lay out any book with vertical lines:  turn.py IN.epub OUT.epub ja"""
import re
import sys
import zipfile

with zipfile.ZipFile(sys.argv[1]) as a, zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_DEFLATED) as b:
    for i in a.infolist():
        data = a.read(i.filename)
        if i.filename.endswith(".opf"):
            data = re.sub(rb"(<dc:language[^>]*>)[^<]*", rb"\g<1>" + sys.argv[3].encode(), data)
        b.writestr(i.filename, data, zipfile.ZIP_STORED if i.filename == "mimetype" else None)
