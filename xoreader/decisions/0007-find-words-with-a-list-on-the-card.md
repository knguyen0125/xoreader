# Find the words of Thai, Lao, Khmer and Myanmar with a list on the card

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-24

## Context and Problem Statement

These four scripts have no spaces between words: a space ends a phrase. A line may end only between two words, and only a word list knows where that is. They also need shaping ([ADR 0006](0006-shape-indic-scripts-on-the-device.md)). How can XOReader show them, and keep normal reading as it is?

## Decision Drivers

* Books in other languages must not get slower, and the normal fonts must not get larger
* A word must not be cut
* The firmware has about 270 KB of free flash. The word lists need 120 to 409 KB each

## Considered Options

1. **No word list**, as KOReader does: lines end inside words, and their right edges are uneven.
2. **Word lists in the firmware.** They do not fit.
3. **Word lists on the SD card, in the folder of the font.**

## Decision Outcome

Chosen option: **3.** Each script is a font family of its own, which a person builds with one command (`scripts/build-indic-fonts.sh khmer`) and copies to the card. The family has the word list. Noto Sans and the XO fonts do not have these letters.

* The lists come from ICU. `tools/words.py` packs a list into a tree of letters with equal parts stored once. The X4 copies it into its flash (`FlashBlobCache`, 1 to 4 places of 128 KB) and reads it there, without RAM.
* `WordFinder` takes the cheapest way through a piece of text. A word of the list is cheap, an unknown syllable is not.
* A long word can also end a line between the shorter words that it consists of. Without this, Khmer and Burmese got wide gaps.
* An even right edge: spaces grow to twice their width at most, and the rest goes between the syllables, 1 or 2 px each. Wider gaps between the words would look like spaces.
* The shaper is no longer an exact copy of CrossPoint's `lib/OtShaper`. `engine/shaper/changes.patch` has the changes, and the firmware links our version for both.

### Positive Consequences

* Better line ends than in KOReader, with the same letter forms.
* 15 KB more flash, nothing else for a book in another language.

### Negative Consequences

* A Thai quotation in an English book shows boxes with the normal fonts.
* The first book waits while the list goes into the flash, once: Khmer 2.5 to 3.3 s, Thai 0.6 s.
* A page needs 0.2 to 0.33 s of layout on the X4, other books 0.04 to 0.09 s.
* Without its word list, a family still works: lines end between syllables.
* Minority languages in the Myanmar script (Shan, Mon) have their letters, but no word list.

### Validation

* `tests/indic/compare.py`: 160,000 words, each glyph and position as in HarfBuzz 15.
* `tests/indic/word_ends.py`: word ends as in ICU, 91 to 99.9 % in random text, 99 % in real text.
* `tests/indic/strange.py`: strange books, damaged fonts and damaged word lists, with the memory checker.
