-- Draws pages of a book with KOReader's engine (crengine), without a window.
-- run.py starts it in the folder of KOReader:
--   ./luajit render.lua BOOK OUT_DIR SIZE_PX LINE_PERCENT MARGIN_L,T,R,B FONT_DIR PAGES
-- PAGES: how many pages from the start of each chapter file. Writes
-- chNNN_pNNN.png and prints "C chapter first_page" and "P chapter page text".
require("setupkoenv")
local ffi = require("ffi")
local Blitbuffer = require("ffi/blitbuffer")
local cre = require("libs/libkoreader-cre")
local book, out, size, line, margins, fonts, count = arg[1], arg[2], tonumber(arg[3]), tonumber(arg[4]), arg[5], arg[6], tonumber(arg[7])
local W, H = 480, 800

cre.initCache("", 0, true, 40)
cre.initHyphDict("./data/hyph/")
for f in io.popen('ls "' .. fonts .. '"/*.ttf ./fonts/noto/*.ttf'):lines() do pcall(cre.registerFont, f) end
cre.regularizeRegisteredFontsWeights(false)
local face = os.getenv("XO_FACE") or os.getenv("XO_FACE") or "Bitter"
cre.setAsPreferredFontWithBias(face, 1 + 128 * 5 + 256 * 5)

local doc = cre.newDocView(W, H, 1)
doc:readDefaults()
local set = function(k, v) doc:setIntProperty(k, v) end
set("crengine.render.requested_dom_version", cre.getLatestDomVersion())
set("crengine.render.block.rendering.flags", 0x7FFFFFFF)  -- "web": as a browser
set("crengine.render.dpi", math.floor(size * 6 + 0.5))     -- one CSS pixel is 1/16 of the text
set("crengine.render.scale.font.with.dpi", 0)
set("crengine.doc.embedded.styles.enabled", 1)
set("crengine.doc.embedded.fonts.enabled", 0)
set("window.pages.two.visible.as.one.page.number", 1)
set("font.hinting.mode", 2)
set("font.kerning.mode", 3)
set("font.face.base.weight", tonumber(os.getenv("XO_WEIGHT") or "400"))
set("crengine.style.space.condensing.percent", 100)
doc:setStringProperty("crengine.textlang.hyphenation.enabled", os.getenv("XO_HYPHENS") or 0)
doc:setStringProperty("window.status.line", 1)  -- 1: none
doc:setStringProperty("crengine.font.fallback.faces", (os.getenv("XO_FACE") and "Noto Serif|" or "") .. "Noto Sans|Noto Sans CJK SC|Noto Serif")
doc:setStyleSheet("./data/epub.css", "")
doc:setStringProperty("font.face.default", face)
local l, t, r, b = margins:match("(%d+),(%d+),(%d+),(%d+)")
set("crengine.page.margin.left", tonumber(l)) set("crengine.page.margin.top", tonumber(t))
set("crengine.page.margin.right", tonumber(r)) set("crengine.page.margin.bottom", tonumber(b))
if not doc:loadDocument(book, false) then print("E cannot open") os.exit(1) end
doc:setStringProperty("font.face.default", face)  -- again: the load can change it
doc:setFontSize(size)
doc:setDefaultInterlineSpace(line)
doc:renderDocument()
local pages = doc:getPages()
print("N " .. pages .. " " .. doc:getFontFace())
local starts = {}
for i = 1, 5000 do
    local ok = doc:isXPointerInDocument("/body/DocFragment[" .. i .. "]")
    if not ok then break end
    starts[i] = doc:getPageFromXPointer("/body/DocFragment[" .. i .. "]")
end
local bb = Blitbuffer.new(W, H, Blitbuffer.TYPE_BB8)
for i, first in ipairs(starts) do
    print("C " .. (i - 1) .. " " .. first .. " " .. ((starts[i + 1] or pages + 1) - first))
    for p = first, math.min(first + count, starts[i + 1] or pages + 1) - 1 do
        doc:gotoPage(p)
        bb:fill(Blitbuffer.COLOR_WHITE)
        doc:drawCurrentPage(bb, false, false, true, false)
        bb:writePNG(string.format("%s/ch%03d_p%03d.png", out, i - 1, p - first))
    end
end
doc:close()
os.exit(0)
