# Join Arabic letters with the shaper, in two styles

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-25

## Context and Problem Statement

Arabic letters join, and most have up to four forms. The engine had a small table that took the forms from characters of Unicode ("presentation forms"). It had no vowel marks in their places, no letters for Urdu, and no font. How can books in Arabic, Persian and Urdu look as their readers expect?

## Decision Drivers

* The letters and marks must stand as in other programs
* The X4 has little memory and flash
* Urdu readers expect the Nastaliq style. Its words go down in steps, so characters with a fixed place cannot show it

## Considered Options

1. **Keep the presentation forms.** No vowel marks in place, and never Nastaliq.
2. **The shaper of the Indic scripts**, with HarfBuzz's Arabic part ported to it.

Fonts: Noto Naskh, Amiri, Scheherazade New, Vazirmatn, Noto Nastaliq Urdu.

## Decision Outcome

Chosen option: **2**, with **Noto Naskh** (Human) for all three languages, and **Noto Nastaliq Urdu** as a second family for Urdu.

* `OtRtl.cpp` has the rules for joining and for the marks. The font has the rest.
* The joined letters go over the border of an element, but not over `<bdi>` or `dir`, as CSS says.
* Even lines have wider spaces, and no longer letters, as KOReader does (Human).
* No drop caps in Arabic text: a large letter would break its word (Human).
* The digits of Persian and Urdu, and a number in the sign of a verse (U+06DD), go through the shaper from left to right.
* The presentation forms stay for fonts that have them and no tables for the shaper (CrossPoint makes such files).

### Positive Consequences

* Two fonts with very different rules work with the same code.
* The limit of three nested directions in text with Arabic letters is gone.
* 7 KB of flash.

### Negative Consequences

* Every word needs the shaper. On the X4, a page needs 0.18 s of layout with Noto Naskh, and 0.6 to 0.8 s with Nastaliq. This work runs in the background.
* A page holds about 7 KB of text. With all vowel marks, a page at 8 or 10 pt ends early.
* U+FDFD, a sentence as one letter, is too wide for the font file. Its words stand in its place.

### Validation

* `tests/indic/compare.py`: 0 words different from HarfBuzz, in both fonts and in four languages.
* `tests/bidi/order.py` and `strange.py`, `tests/indic/strange.py`: with Arabic letters, marks and numbers.
* `tests/bidi/arabic.py`: a test book, in `tests/page-check.sh`.
