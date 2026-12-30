#!/usr/bin/env python3
"""An OTF font (CFF outlines) from a TTF font, for the tests: make-otf.py FONT.ttf OUT.otf"""
import sys
from fontTools.ttLib import TTFont
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.pens.qu2cuPen import Qu2CuPen
from fontTools.pens.recordingPen import DecomposingRecordingPen
src,dst=sys.argv[1:]
f=TTFont(src); gs=f.getGlyphSet(); cs={}
for g in f.getGlyphOrder():
    p=T2CharStringPen(f['hmtx'][g][0],gs); q=Qu2CuPen(p,1.0,all_cubic=True,reverse_direction=True)
    r=DecomposingRecordingPen(gs); gs[g].draw(r); r.replay(q); cs[g]=p.getCharString()
for t in ('glyf','loca','gvar','fpgm','prep','cvt ','gasp','hdmx','VDMX','LTSH'):
    if t in f: del f[t]
fb=FontBuilder(font=f); fb.isTTF=False
m=f['maxp']; n=m.numGlyphs
fb.setupCFF(f['name'].getDebugName(6),{},cs,{})
m.tableVersion=0x00005000; m.numGlyphs=n
f.sfntVersion='OTTO'; f.save(dst)
