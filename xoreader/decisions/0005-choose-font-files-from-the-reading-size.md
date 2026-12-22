# Choose the font files from the reading size

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-23

## Context and Problem Statement

A `.cpfont` file holds one size, and the X4 cannot resize letters ([ADR 0002](0002-use-pre-rendered-bitmap-fonts.md)). A book can ask for any size. A family had 12 files from 6 to 27 pt (266 MB with Chinese, Japanese and Korean), and nobody could say why each one was there. Which files must a family have?

## Decision Drivers

* Each file has a reason
* A user thinks of one size: the size of the text
* No complicated rules in the engine
* Space on the card is cheap, but a copy of many large files takes long

## Considered Options

1. **A fixed list** of sizes for every family
2. **Files from the reading size**: the user selects the text size, the builder adds the rest
3. **Roles in the engine** (note, small heading, large heading), each with its own size
4. **Outlines for large letters**, drawn on the X4

## Decision Outcome

Chosen option: **2.** For each reading size S, the builder makes S, S - 4 (numbers), S - 2 (notes), S + 2 (small headings), S + 6 (large headings) and one file for drop caps.

* **Drop caps fill two lines.** The letter is one line higher than the capitals of the text. So the size depends on the font: S x (1 + line height / height of the capitals). For 14 pt: Bitter 38, Noto Sans 41.
* **All files have the same letters.** There is no exception to remember, and drop caps and large titles work in every language.
* **The engine takes the nearest file**, at most 10 % larger than the book asks for. The files are the scale, so option 3 is not necessary: for 14 pt text, both give the same sizes.
* **Flag `0x0008`** in the header marks a support size. The X4 offers only the files without it.

### Positive Consequences

* One reading size needs 6 files: XO-Bitter 15 MB, XO-Bitter-CJK 191 MB.
* 2 x, 3 x or 4 x in a book are no special case.

### Negative Consequences

* A heading of 1.5 x at 14 pt gets 20 pt, not 21. Sizes from 22 to 34 pt also get 20 pt.
* A new reading size needs a new build. All four sizes with Chinese have about 670 MB.
* The font of the drop caps is half of the space, for few letters.

Option 4 stays possible later: only letters above the text size, where hinting is not important.

### Validation

* `fonts/tests/`: the list of files, and the height of a drop cap (at most 1 px off).
* `tests/fonts-engine/sizes.cpp`: which file a text size takes.
* 10 test books, 11 million letters at each text size: the sizes that they use.
