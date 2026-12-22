# XOReader feature test book

An SE-style EPUB with one test for each Standard Ebooks (SE) pattern, plus cases for other scripts, font features and stress. Human uses it to check rendering by eye in `xo-sim`, and later on the X4.

* Source: `book/`, an SE draft made with `se create-draft` (SE toolkit 4.1.1). The CSS is SE's own `core.css` and `se.css`, plus SE's templates for verse, letters and drama in `local.css`.
* Lint: `se lint` gives 0 errors. `book/se-lint-ignore.xml` lists the errors that the stress chapter and the test metadata cause on purpose.
* Each test starts with a line "Expected: …". This file has the same list, with the results.

## Build and view

```sh
tests/se-features/build.sh                     # lint, build, render with the xo and baseline builds at 14 pt
SIZE=7 tests/se-features/build.sh              # another body size, in pt
scripts/run-sim.sh build/se-features/test-author_xoreader-feature-test.epub
```

| Output | Path |
|---|---|
| EPUB | `build/se-features/test-author_xoreader-feature-test.epub` |
| Pages, XOReader engine | `out/se-features/xo/test-author_xoreader-feature-test/` |
| Pages, baseline (SDK engine) | `out/se-features/baseline/test-author_xoreader-feature-test/` |

Notes:

* `se build` makes the "compatible" EPUB. It changes each `[epub|type~="x"]` selector to a class (`.epub-type-contains-word-x`) and the SVG title page to PNG. Most readers get this file.
* The simulator applies every CSS file of the book to every chapter, not only the files that the chapter links.

## Contents

| File | Tests |
|---|---|
| `titlepage`, `imprint`, `colophon`, `uncopyright` | SE boilerplate, `se.css` |
| `dedication`, `epigraph`, `halftitlepage` | Front matter patterns |
| `part-1` | Part title page |
| `chapter-1` | Ordinal heading, paragraphs, `<br>`, scene break, bridgehead, blockquote, `p.continued` |
| `chapter-2` | Ordinal + title heading, `i`, `em`, `b`, `strong`, `abbr`, era, foreign words, ship and book names, `cite`, Roman numerals, `q`, `sup`, `sub`, noteref |
| `chapter-3` | Title-only heading, old-style figures, quotes, dashes, two-em and three-em dashes, ellipses, fractions, no-break spaces |
| `chapter-4` | Label + ordinal + title heading with an epigraph in `<header>`, poem, song |
| `chapter-5` | Letter: dateline, salutation, valediction, signature, postscript |
| `chapter-6` | Drama table: personas, inline and row stage directions |
| `chapter-7` | Ordered and nested lists, table, bordered table, definition list, nested blockquote with `cite` |
| `chapter-8` | PNG with transparency, JPEG, `figure` and `figcaption` |
| `part-2` | Part title page |
| `chapter-9` | Vietnamese: stacked diacritics, small caps with diacritics |
| `chapter-10` | Latin Extended, polytonic Greek, Cyrillic, Hebrew, Arabic, Japanese, Chinese, Korean, symbols, emoji |
| `chapter-11` | Ligatures, ß, kerning, old-style figures, small caps, all small caps, bold and italic faces, combining marks |
| `chapter-12` | Stress: long words, URL, 20 nested `div`, empty elements, invisible characters, `display: none`, `visibility`, `text-transform`, `letter-spacing`, font sizes, negative margin, % indent, `line-height`, drop cap, `:not`, `:nth-child`, `[class^=]`, book `!important`, `:has`, `style` attribute, missing image |
| `endnotes` | Endnote list and back link |

## Results: 2026-12-21, 14 pt, AA off (text black and white, images in 4 gray levels), hyphenation off

Reviewed page by page on 2026-12-21 (all 61 pages), after the fixes for `visibility`, zero-width characters, missing-glyph boxes, the JPEG black-to-white wrap, table and image margins, image `width`/`max-width`, collapsed paragraph margins, table row fit, and the CJK font family (layout revision 1025). Before that: the fixes for all small caps, `text-transform`, the superscript raise and size, old-style and fraction figures, right margins, centered blocks, chapter-start top margins, list markers, table columns, table borders, whole tables and repeated table headers (layout revision 1015).

Status: **Pass**, **Partial** (the main point is correct, a detail is wrong) or **Fail**.

### SE patterns

| Test | Expected | XOReader | Baseline |
|---|---|---|---|
| Title page | SVG title as an image, full width, 3 em top margin; hidden text | **Partial**: image shows with its 3 em top margin, text hidden; the SVG is drawn at its own size, not full width | **Partial**: same |
| Imprint | Centered logo; justified paragraphs, 75 % wide, smaller | **Pass**: logo at `max-width: 25%` below the 3 em header margin; paragraphs 75 % wide and smaller | **Fail**: no paragraphs |
| Dedication | Centered, upright, top margin | **Pass** | **Fail**: no text |
| Full-page epigraph | Centered block, italic, `em` upright, citation in small caps | **Pass**: centered block, 80 % wide, below its 3 em top margin | **Fail**: only the citation shows |
| Half title page | Title one fifth down the page | **Pass** | **Fail**: not shown |
| Part title page | "Part I" bold small caps, title in small caps, one fifth down | **Pass** (`hgroup:has(h2)` sets 4.5 em in SE; the engine skips `:has()` and uses the 3 em heading margin) | **Fail**: heading only |
| Ordinal heading, first paragraph, indents | Centered small caps; no indent after a heading, `hr` or `p.continued` | **Pass** | **Fail**: paragraphs not shown |
| `<br>` address | Each line on its own line, no leading space | **Pass** | **Fail** |
| Scene break | Centered rule, 25 % wide | **Pass** | **Fail** |
| Bridgehead | Centered italic | **Pass** | **Fail** |
| Blockquote | 2.5 em margins on both sides | **Pass** | **Fail** |
| `i`, `em` in `i`, `b`, `strong` | Italic; upright inside; small caps at regular weight | **Pass** | **Fail** |
| Era abbreviation "AD" | All small caps | **Pass** | **Fail** |
| `sup` | Raised superscript, as in "1st" and "mc²" | **Pass**: 0.75 em, raised by a third of the paragraph size (about 10 px); the top of "st" lines up with the top of "1" | **Fail** |
| `sub`, noteref | Lowered subscript; small raised noteref | **Pass** | **Fail** |
| Old-style figures | `oldstyle-nums` | **Pass**: Bitter's `onum` figures from the `.cpfont` figure block | **Fail** |
| Fractions with a fraction slash ("3⁄8") | Numerator and denominator figures, like ½ | **Pass**: Bitter's `numr` and `dnom` figures | **Fail** |
| Quotes, dashes, ellipses, no-break spaces | Curly quotes; dashes and ellipses do not start a line | **Pass** | **Fail** |
| Two-em and three-em dashes (⸺ ⸻) | One continuous dash | **Partial**: drawn as separate dashes with gaps | **Fail** |
| Heading with epigraph in `<header>` | Centered, italic epigraph, citation below | **Pass** | **Partial**: only the citation |
| Poem | Block centered; hanging lines; `i1`, `i2` indents; blank line between stanzas | **Partial**: lines, indents and stanzas correct; the block is not centered (`display: table`) | **Fail** |
| Song | Same as the poem | **Partial**: same as the poem | **Fail** |
| Letter | Right dateline, no indent after salutation, right valediction, small-caps signature, left postscript | **Pass** | **Fail** |
| Drama | Two columns; persona right-aligned in small caps; stage directions italic in parentheses | **Partial**: two columns, persona right-aligned in small caps, speech beside it, rows spaced; parentheses from `::before` and `::after` missing. The persona column is wider than `width: 20%` because "Polonius" in small caps needs more (as in a browser) | **Partial**: cells stack, persona right-aligned |
| Ordered and nested lists | Numbers and bullets, indents | **Pass**: numbers and bullets hang left of the text | **Fail** |
| Table | Three columns, 1 em above | **Pass**: columns side by side, sized by their content (automatic table layout); the 1 em top margin shows | **Fail** |
| Table with `border: 1px solid` cells | One line around every cell; a table that fits on one page is not split | **Pass**: it starts on the next page when the space left is too small | **Fail** |
| Long table with `<thead>` | Splits across pages; whole rows; the header row repeats on each continued page | **Pass**: continued pages are full (8 rows) (`--no-repeat-thead` turns the repeat off) | **Fail** |
| Definition list | Bold term, indented definition | **Pass** | **Partial**: terms only |
| Nested blockquote, `cite` | Inner one more indented; citation italic, right, title upright | **Pass** | **Partial**: citation only |
| PNG with transparency | Centered, transparent parts white | **Pass** | **Pass** |
| JPEG | Centered, as wide as the text | **Pass**: dithered to 4 gray levels (the white dots in black areas, from a decoder wrap, are fixed) | **Partial**: same |
| `figcaption` | Centered italic | **Pass** | **Pass** |
| Endnotes | Numbered list; back link ↩ | **Pass** with the CJK family (↩ from its fallbacks); **Partial** with the plain family (↩ shows as a box) | **Fail** |
| Colophon, Uncopyright | Centered colophon with small caps names; italic Uncopyright verse; 1 em between Uncopyright paragraphs | **Pass** (the rules between colophon paragraphs from `p + p::before` are missing). Paragraph margins now collapse | **Fail** |

### Scripts and font features

| Test | Expected | `ND_Bitter_M_SC` | `ND_Bitter_M_SC_CJK` |
|---|---|---|---|
| Vietnamese text and small caps | All diacritics; small caps with diacritics | **Pass** | **Pass** |
| Latin Extended | All glyphs | **Pass** | **Pass** |
| Greek, monotonic letters | All glyphs | **Pass** | **Pass** |
| Greek, polytonic letters (ἀ ῇ ὁ) | All glyphs | **Pass** (`greek` preset added) | **Pass** |
| Cyrillic and Cyrillic small caps | All glyphs; small caps | **Pass** | **Pass** |
| Hebrew | Right to left | **Fail**: boxes | **Pass** |
| Arabic | Joined letters, right to left | **Fail**: boxes | **Fail**: boxes (not in the font; needs shaping) |
| Japanese, Chinese, Korean | CJK glyphs | **Fail**: boxes | **Pass** |
| Symbols | All glyphs | **Pass** (U+2100–214F added: № ℔) | **Pass** |
| Emoji | Emoji glyphs | **Fail**: boxes | **Pass** (monochrome Noto Emoji) |
| Ligatures fi, fl | Ligature glyphs | **Pass** | **Pass** |
| Ligatures ff, ffi, ffl | Ligature glyphs | **Pass**: Bitter's `f_f`, `f_f_i` and `f_f_l` glyphs at U+FB00, U+FB03 and U+FB04. "Shelfful" also gets ff, as in browsers: Bitter has no exception for it. | **Pass** |
| ß and "ss" | ß as one letter; "ss" stays | **Pass** | **Pass** |
| Kerning | Close pairs (AV, To, Ya) | **Pass** (by eye) | **Pass** (kerning kept only for Latin, Greek, Cyrillic, Vietnamese and punctuation, so the class count stays under 255) |
| Small caps (`b`) | Real small caps | **Pass** | **Pass** |
| All small caps (acronym) | Capitals as small caps | **Pass** | **Pass** |
| Bold, italic, bold italic | Real faces | **Pass** | **Pass** |
| Combining marks | Marks on their letters | **Pass** | **Pass** |

### Stress

| Test | Expected | XOReader |
|---|---|---|
| Long words | Break at the line end; nothing off the page | **Partial**: hyphenation is off by default, so long words break without a hyphen |
| Long URL | Breaks after `/`, no hyphens | **Pass** with the default settings (with `--hyphenate`, hyphens go inside the URL) |
| No break opportunity | Forced break | **Pass** |
| 20 nested `div` | Text shows | **Pass** |
| Empty elements | No blank lines, no extra spaces | **Pass** |
| Zero-width space | No visible space | **Pass**: no width; a line can break there |
| Word joiner, soft hyphen, U+FEFF, no-break spaces | No visible effect | **Pass** |
| `display: none` span | Hidden | **Pass** |
| `visibility: hidden` | Gap | **Pass**: "visible [gap] text" |
| `text-transform: uppercase` | Capitals | **Pass** |
| `letter-spacing` | Letter-spaced | **Pass** |
| `font-size: 2em`, `.5em` | Bigger, smaller | **Pass** |
| Negative `margin-left` | Starts left of the margin | **Pass**: moves left, at most to the page edge |
| `text-indent: 50%` | Half-width indent | **Pass** (the test rule now outranks `p.xo-expect + p`, which set the indent to 0 in a browser too) |
| `line-height: 3` | Triple spacing | **Pass**: CSS half-leading; the book's line-height is followed unless the reader sets one (`--line-height`) |
| Drop cap (`::first-letter`, `float`) | Large first letter | **Partial**: a drop cap beside the first 2 lines; the largest font file (27 pt) is too small for 3 lines |
| `:not()`, `[class^=]`, `:has()` | Applied | **Pass** for `:not()` and `[class^=]` (values up to 16 characters). `:has()` works (chapter pre-pass), but SE's build rewrites it to classes, and wrongly for this test (`class="has-p.xo-marker"`), so the built book cannot pass it; a copy with raw `:has()` passes |
| `:nth-child(2)` | Only the second line bold | **Pass** |
| Book `!important` (`text-align: right`) | Right-aligned | **Pass** |
| `style` attribute | Centered | **Pass** |
| Missing image | No hole, chapter continues | **Pass** |
| Missing glyph | A visible box, so missing text shows | **Pass**: a hollow 0.55 em box (combining marks and format characters stay invisible) |

## Main findings

| Finding | Effect | Where to look |
|---|---|---|
| Fixed: ff, ffi and ffl ligatures | Bitter's ligature glyphs have no codepoint, so the `.cpfont` build left them out. `scripts/figure_blocks.py` now maps them to U+FB00, U+FB03 and U+FB04; the converter then writes the chained pairs (f+f, ﬀ+i, ﬀ+l). | `scripts/figure_blocks.py` |
| Fixed: whole tables and rows, repeated headers | The table pre-pass also estimates each table's height. A table that fits on one page but not in the space left starts on the next page; a row that does not fit starts on the next page. `<thead>` rows (up to 32 runs, 1 KB of text) repeat at the top of each continued page; the reader option `--no-repeat-thead` turns this off. | `tableStart`, `theadEnd`, `tableRepeatHeader` in `ChapterLayout.cpp` |
| Fixed: table borders | `border` and `border-top/right/bottom/left` (solid lines, collapsed) on `table`, `tr`, `td` and `th` draw as filled boxes, like the `hr` rule. A table split across pages gets its lines on both pages. The page image limit is 32 higher for these lines. | `tableStart`, `tableEnd`, `tablePageBreak` in `ChapterLayout.cpp` |
| Fixed: list markers and table columns | Lists get hanging markers from `list-style-type`. A pre-pass over chapters with `<table` measures each column (widest word and widest cell, with the font, small caps included). Cells then sit side by side, sized as a browser's automatic table layout does; a cell that runs past the page continues on the next page in its column. No `colspan` or `rowspan`. | `listStart`, `tableStart`, `TableCollector` in `ChapterLayout.cpp` |
| Fixed: right margins, centered blocks, top margins | The engine had only a left inset. It now has a right inset, centers blocks with a % `width` or `max-width` and auto side margins (`display: inline-block` counts as a block), keeps the CSS top margin of the first block of a chapter file, and reads a % `margin-top` as a share of the text width. | `pushState` and `latchParagraph` in `ChapterLayout.cpp` |
| Fixed: old-style figures and fractions | The `.cpfont` build leaves out glyphs without a codepoint. `scripts/figure_blocks.py` adds Bitter's `onum`, `numr` and `dnom` digits at U+EB00–U+EB29. The engine reads `font-variant-numeric`, and maps digits around U+2044 to numerators and denominators. | `text/FigureBlock.h`, `scripts/figure_blocks.py` |
| Fixed: all small caps and `sup` | `se build` writes `all-small-caps` as `small-caps` + `text-transform: lowercase`. The engine now reads `text-transform`. The superscript raise is now a third of the paragraph size, not of the superscript size. | `text/CaseMap.h`, `ChapterLayout.cpp` |
| Baseline hides almost all text | The SDK matcher uses only the last part of a selector, so `se.css`'s title-page rule (`... p { position: absolute; left: -999em }`) hides every `p` | SDK FreeInkBook (the reason for ADR 0003) |
| Missing glyphs | Only Arabic (needs shaping) in `ND_Bitter_M_SC_CJK`; the plain family also lacks Hebrew, CJK, ↩ and emoji. A missing glyph now shows as a box. | `CJK=1 scripts/build-cpfonts.sh` (about 530 MB, 12 sizes) |
| Fixed: JPEG white dots | TJpgDec stored unclipped 16-bit gray values; black wrapped to white | `third_party/tjpgd/tjpgd.c` (BYTECLIP) |
