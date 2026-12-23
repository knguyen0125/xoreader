# Shape Indic scripts on the device

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-24

## Context and Problem Statement

In Hindi, Bengali, Tamil and other Indic scripts, letters change their shape and their sequence with the letters around them. Without rules for this ("shaping"), the text cannot be read. [ADR 0004](0004-build-fonts-with-one-typescript-program.md) decided: no shaper on the X4. CrossPoint has one since July 2026. How can XOReader show these scripts?

## Decision Drivers

* The page must look as in KOReader, which uses HarfBuzz
* Latin text must stay as fast as it is, with the same pages
* The X4 has about 40 KB of free memory while it lays out a chapter
* Lookup, clippings, bookmarks and sync need the text of the book

## Considered Options

1. **All syllables in the font.** The number of syllables is too large.
2. **HarfBuzz** in the engine: too large for the X4.
3. **CrossPoint's `OtShaper`**, a small port of HarfBuzz's rules (MIT and Old MIT), only for words of these scripts.

## Decision Outcome

Chosen option: **3.** `engine/shaper` is a copy of CrossPoint's `lib/OtShaper`. The firmware links CrossPoint's own files, and `test.sh` compares both.

* A word is one unit of the layout. `shapeIndic` finds the words of a paragraph and measures them once. `decodeShaped` gives a number behind Unicode for a word, as it gives one glyph for a ligature.
* A page stores the glyphs of a word in 2 to 6 bytes each, and the text of the book behind them (`text/Shaped.h`). Drawing a page needs no shaper.
* The fonts are `.cpfont` files with a shaping part, from CrossPoint's converter. Its Manage Fonts has them too.
* On the X4 the tables of a font (8 to 97 KB) are a copy in flash (`FlashBlobCache`), not in memory.
* A word that is wider than a line is divided between its syllables.

### Positive Consequences

* Ten scripts: Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam, Sinhala.
* 17 KB more flash. No other book changes: all golden pages are the same.

### Negative Consequences

* These fonts come from CrossPoint's Python converter. XOReader's own font builder cannot make the shaping part, so they have no small capitals, and 18 pt is the largest size.
* A family has one script. A Hindi quotation in an English book needs a font with both.
* A page at 8 pt can need more memory than it has. Then it ends some lines earlier.
* No hyphens, no drop caps in these scripts.

### Validation

* `tests/indic/compare.py`: 36,000 real and random words, each glyph and position as in HarfBuzz 15.
* `tests/indic/strange.py`: strange books with the memory checker. No letter lost, each word at its place, also with damaged fonts.
