# Show Hebrew with the rules of Unicode and one flag for each run

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-24

## Context and Problem Statement

The engine had a short version of the rules for text from right to left. Numbers, brackets and English words could stand in a wrong place, short lines started at the left, and lists, tables and drop caps were not mirrored. How can Hebrew books look as their readers expect, without a change for all other books?

## Decision Drivers

* No page of a book without such text may change, and it must not get slower
* Bookmarks, words, notes and clippings must stay correct
* The X4 has little memory: a layout may use 42 KB
* The normal fonts must not get larger

## Considered Options

1. **CrossPoint's `lib/MiniBidi`.** It takes 128 characters at most, and `xoreader/` uses no CrossPoint code.
2. **Text in the runs as it is drawn**, turned around, as before. Each program that reads a run must turn it back, and marks lose their letters.
3. **The complete Unicode algorithm, and text in reading order** with a flag for the direction of the pen.

## Decision Outcome

Chosen option: **3.**

* `text/Bidi.h` has the rules (UAX #9, Unicode 16) for one paragraph. A paragraph without a letter from right to left does not use it.
* `PageTextRun::rtl`: the pen starts at the right end. The runs of a line are in the sequence of the text, not of the page. So places, words and clippings needed nearly no change.
* The direction comes from `dir`, `direction`, `<bdi>`, `<bdo>` and the invisible signs. When the book says nothing, most letters of a paragraph decide. In a book in Hebrew or Arabic, one letter in five is enough.
* `start` and `end` are values of their own for `text-align`. The margins of the built-in stylesheet change sides.
* Only words with vowel points go through the shaper. A family for the card has the letters (`scripts/build-indic-fonts.sh hebrew`), as with Thai.
* The buttons keep their meaning (Human): "Next" is the next page in each book.

### Positive Consequences

* Of 1,617 reference pages, only pages with Hebrew changed.
* Arabic can use all of this. It still needs its letter forms and a font.

### Negative Consequences

* 24 KB of flash.
* The menus and the library show Hebrew titles as CrossPoint does.
* With Arabic letters, a paragraph has only three bits for a level. More than three nested directions can be in a wrong order there, until Arabic uses the shaper.

### Validation

* `tests/bidi/bidi.cpp`: 953,655 cases of Unicode.
* `tests/bidi/order.py`: random lines against python-bidi.
* `tests/bidi/strange.py`: strange books with the memory checker.
* `tests/indic/compare.py`: vowel points as in HarfBuzz.
