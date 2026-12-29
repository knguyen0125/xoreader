# One backup font for each script

* Status: accepted, on the branch `xoreader-ttf`
* Deciders: XOReader project owner
* Date: 2026-12-29

## Context and Problem Statement

A family had to contain every letter: `XO-Bitter-CJK` is Bitter with WenKai inside. A reader who wants Bitter, WenKai for Chinese and a third font for Khmer had to change the font for each book, and each change makes the prepared pages of that book again. How can one book use several fonts, with 100 KB of free memory?

## Decision Drivers

* The reader can choose every font, but does not have to
* An English book keeps its memory
* A new Khmer font does not change the pages of an English book
* TTF and `.cpfont` files work together

## Considered Options

1. **One list of fonts**, tried one after the other, as KOReader does. WenKai has Latin letters too, so it would answer for letters that another font should have.
2. **A font for each kind of letter**: 16 scripts, Chinese, Japanese, Korean, and all other letters.
3. **Another font for each book.** A second place for the same setting, and no help for a book with two scripts.

## Decision Outcome

Chosen option: **2**.

* `text/LetterKinds.h` gives the kind of each letter. The reading font comes first, then the font of the kind, then the font for all other letters.
* The engine asks for a font at the first letter that needs it, also in the middle of a layout (`CpFamily::onKind`). Only then does the font take memory: 3.5 to 4.7 KB. All caches are shared.
* A font that has no index yet stops the layout. The X4 closes the book, makes the index in the frame buffer, and opens the book again.
* The page file has the kinds of its letters and a number of their fonts. With another font, only chapters with such letters are laid out again.
* A shaped letter is a glyph number, so its script says which font (`letterKinds::shapedBase`).
* **Chinese or Japanese?** In this sequence: the mark in the book (`lang`), kana in the paragraph, the language of the book, else Chinese. The run has the flag `kStyleJapanese`.
* A paragraph in a script with high signs (Khmer, Lao, Hindi) gets the line height of its font.
* "Automatic" prefers WenKai for Chinese and Japanese, Noto Serif for all other letters, and a font with "Serif" or "Naskh" in its name for a script. A choice of the reader also wins over the reading font.

### Positive Consequences

* One font for reading, and each script in the font that the reader likes.
* No font change for a book in another script.

### Negative Consequences

* A Chinese page takes about 200 ms to draw, an English one 40 ms.
* At most 7 backup fonts in one book. The letters of more scripts are boxes.
* A danda that stands alone comes from the font of the book's language, else from the Devanagari font. In a book in another language with two Indic scripts, that can be the wrong one of the two.
* Scripts with shaping still need `.cpfont` files.
