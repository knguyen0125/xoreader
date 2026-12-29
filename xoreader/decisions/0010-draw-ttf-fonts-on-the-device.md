# Draw TTF and OTF fonts on the device

* Status: trial, on the branch `xoreader-ttf`
* Deciders: XOReader project owner
* Date: 2026-12-29
* Changes: [ADR 0002](0002-use-pre-rendered-bitmap-fonts.md), for fonts that are not `.cpfont` files

## Context and Problem Statement

[ADR 0002](0002-use-pre-rendered-bitmap-fonts.md) decided: XOReader has only letters that a computer drew (`.cpfont`), because the X4 has no memory to draw them. Witch Reader showed that this is not right: it draws TTF fonts on the X3 and X4. A reader wants to copy a font to the card and use it. How can XOReader do that, with 100 KB of free memory and page turns as fast as before?

## Decision Drivers

* At least 100 KB free while a page shows
* No slower page turns
* The layout, the page files and the drawing of pages stay as they are
* The font builder on a computer is not necessary for a new font

## Considered Options

1. **Only `.cpfont`**, as before.
2. **FreeType on the device.** 188 KB of flash, and 165 KB were free.
3. **Draw each letter once, and keep it on the card** in the form of a `.cpfont`, with the small drawing code of Witch Reader.

## Decision Outcome

Chosen option: **3** (Human's idea, 2026-12-29).

* A TTF family looks to the engine like a set of `.cpfont` files (`FontFileSource`), as the Noto Sans in the firmware does.
* Its **index** has the letters, widths, kerning classes, small capitals, figures and ligatures. The X4 makes it once: 6 to 8 s for a Latin font, 11 s for a variable one, 12 to 18 s for CJK.
* Its **image files**, one for each size, grow: a letter is drawn when a page needs it for the first time. After that, it is read as from a `.cpfont`.
* The letters of the next 4 pages are drawn while the reader reads. A press stops this after the letter in work.
* **Variable fonts** have the weights of their axis. The reader selects one for the text and one for bold (Human).
* The drawing code is from Witch Reader (`engine/ttf/raster`, MIT, with FreeType's `ftgrays.c`). It has the darker edges of the font builder.

### Measured on the X4 (14 pt)

| | XO-Bitter (`.cpfont`) | Bitter (TTF) |
|---|---|---|
| Free memory while a page shows | 105 KB | 101-105 KB |
| Page with known letters | 40-90 ms | 30-90 ms |
| A new letter | - | 3 ms, variable font 5 ms |
| First page of a new font (58 to 110 letters) | - | 0.4 to 0.7 s |
| Space on the card for the family | 66 MB | 0.6 to 0.8 MB |

| A new CJK letter | Time |
|---|---|
| LXGW WenKai (TrueType outlines) | 12 ms |
| Noto Serif CJK (CFF outlines) | 30 ms: a letter needs about 25 reads of the card |

### Positive Consequences

* Any TTF or OTF font works, in every size, with its own small capitals and kerning.
* The kerning is the one of HarfBuzz for each pair (`tests/ttf/compare.py`). The font builder had 3,599 wrong pairs in XO-Bitter (repaired on 2026-12-29).

* Since 2026-12-30, the scripts with shaping work too (Arabic, Hindi, Thai, Khmer and 13 others), also with variable fonts. Each word is as in HarfBuzz, and the pages are the ones of the `.cpfont` families, to the pixel (`tests/ttf/parity.sh`).
* Code has monospace letters: Noto Sans Mono in the firmware (25 KB) is a source of each family.

### Negative Consequences

* 102 KB more flash (99 % in use).
* At 10 pt, marks on Vietnamese letters are less clear than in a `.cpfont`.
* The first page with new CJK letters takes 1 to 5 s when the reader jumps there.
* A font with shaping needs a copy of its layout tables in flash (one to four places of 128 KB, once).
* Missing letters come from another font since [ADR 0011](0011-one-font-for-each-script.md).
