# CSS support

This table shows what XOReader does with the CSS of a book. It supports goal 1 in [GOALS.md](GOALS.md). The source is the parser (`engine/FreeInkBook/src/css/Css.cpp`) and the layout (`src/layout/ChapterLayout.cpp`). When a property is added, this file changes in the same commit.

**Books** is the number of EPUB files that use the property, of 643 files (2026-12-23). It shows what matters in practice.

| Sign | Meaning |
|---|---|
| ✅ | Works as in a browser, as far as a page allows |
| 🟡 | Works in part. The notes say what is missing. |
| ❌ | Ignored |
| – | Not a goal (see GOALS.md) |

## Text

| Property | | Books | Notes |
|---|---|---|---|
| `font-size` | ✅ | 584 | Lengths, %, and all key words. The result is 30-250 % of the reader's size. |
| `font-weight` | 🟡 | 583 | Normal and bold. 600 and more is bold. |
| `font-style` | ✅ | 571 | `oblique` is italic |
| `font-variant`, `font-variant-caps` | 🟡 | 298 | `small-caps`, `all-small-caps`, with real small capitals of the font |
| `font-variant-numeric` | 🟡 | 226 | `oldstyle-nums`, `lining-nums`. Not: `tabular-nums` and fractions. |
| `font` | 🟡 | 27 | Style, weight, small caps, size, line height, and monospace |
| `font-family` | 🟡 | 275 | `monospace` and names of fonts for code (`Courier`, `Consolas`, `... Mono`) give monospace letters, when the font on the card has them (the XO families). Other names: the reader selects the family. |
| `line-height` | ✅ | 499 | At least half the text size, at most half a page. With more than one line, at least 1.06, and in a heading as much as its letters need, so that they do not touch. The reader's line spacing wins over it. |
| `letter-spacing` | ✅ | 50 | -0.2 to 1 em |
| `word-spacing` | ❌ | < 9 | The reader has a setting |
| `text-align` | ✅ | 594 | `left`, `right`, `center`, `justify`, `start`, `end`. Justified headings are set left. |
| `text-indent` | ✅ | 570 | Negative too. Limited so that no letter leaves the page. |
| `text-transform` | ✅ | 248 | `uppercase`, `lowercase`, `capitalize` |
| `text-decoration` | 🟡 | 255 | `underline`, `line-through`. Not: `overline`, line styles. |
| `vertical-align` | 🟡 | 453 | Text: `super`, `sub`. Both also take a length or %, up to 1 em. Images in a line: also `middle`, `top`, `bottom`. |
| `white-space` | ✅ | 272 | `pre`, `nowrap`, `pre-wrap`, `pre-line`. A long line of `pre` wraps, because a page cannot scroll. |
| `hyphens` | 🟡 | 287 | `none` and `manual` forbid hyphens. `auto` does not turn them on: that is a setting of the reader, off by default. 14 languages have patterns, English in two kinds. Other languages, and words with another `lang` than the book, get no hyphens. |
| `word-break`, `overflow-wrap` | ❌ | 26 | A word that is too long is always cut |
| `text-wrap`, `hanging-punctuation` | ❌ | 224 | |
| `visibility` | ✅ | 28 | `hidden` keeps its space |
| `color` | – | 380 | Text is black |
| `lang` (HTML) | ✅ | - | Chinese characters get the Japanese or the Chinese font (`lang="ja"`, `lang="zh"`), and in both the form of the region: Japan, Korea, mainland China, Taiwan or Hong Kong. The region of Chinese is the one of the book, also for a part with another `lang`. No hyphens in words of another language. |
| `text-emphasis-style`, `text-emphasis-position` | ✅ | - | Also with `-webkit-` and `-epub-`. Dot, circle, double circle, triangle, sesame, filled or open. A sign of the book in quotes shows as a dot. Without a position: over the line in Japanese, under it in Chinese. Not over a word with `<ruby>`. |
| `direction`, `unicode-bidi` | ✅ | < 9 | With `dir`, `<bdi>` and `<bdo>`. Without them, the letters of the paragraph and the language of the book decide. |
| `writing-mode` | 🟡 | 0 | `vertical-rl` on `<html>` or `<body>`, in Chinese and Japanese books, also with `-webkit-` and `-epub-`. `vertical-lr` shows as horizontal. No orphans and widows without a rule of the book. |
| `text-combine-upright` | 🟡 | 0 | Up to three letters in the space of one, also `digits 2` for an element that has only digits. More letters lie on their side. |

## Blocks and pages

| Property | | Books | Notes |
|---|---|---|---|
| `margin` and its four sides | 🟡 | 592 | Margins collapse as in CSS. Negative at the top, bottom and left, but no line goes into another one. Large side margins are limited: the text keeps a width of 8 em. |
| `padding` and its four sides | ✅ | 485 | |
| `border` and its parts | 🟡 | 488 | Width, sides, `solid`, `dotted`, `dashed`, `double`. Tables: solid only. |
| `width` | 🟡 | 546 | Images, table columns, floats, blocks. A block of text is at least 8 em wide. |
| `max-width` | ✅ | 351 | |
| `height` | 🟡 | 493 | Images only |
| `max-height`, `min-height`, `min-width` | ❌ | 139 | An image is never higher than the page |
| `display` | 🟡 | 558 | `none`, `block`, `inline`, `inline-block`, `list-item`. `flex` and `grid` are blocks. A flex column with `justify-content: center` and most of the screen as `min-height` stands in the middle of its page (dedications of Standard Ebooks). The table values are ignored: only table elements make a table. |
| `float` | 🟡 | 78 | Images, and blocks with a width. Without a width: an ordinary block. |
| `clear` | ✅ | 50 | |
| `page-break-before`, `break-before` | ✅ | 120 | `always`, `avoid`, `left`, `right`, `page` |
| `page-break-after`, `break-after` | ✅ | 346 | |
| `page-break-inside`, `break-inside` | ✅ | 330 | A block higher than half a page is divided |
| `orphans`, `widows` | ✅ | 51 | |
| `position` | 🟡 | 259 | Only to hide text that is moved far outside |
| `background`, `border-radius`, `box-shadow` | – | 389 | |
| `overflow`, `opacity`, `transform` | – | 23 | |

## Lists, tables and generated text

| Property | | Books | Notes |
|---|---|---|---|
| `list-style-type`, `list-style` | 🟡 | 160 | Disc, circle, square, decimal, roman, latin, none. Not: Greek, Armenian, leading zeros. |
| `list-style-position` | ✅ | 27 | |
| `list-style-image` | ❌ | 10 | |
| `content` | 🟡 | 262 | Text of at most 15 bytes, `open-quote`, `close-quote`. Not: counters, `attr()`, images. |
| `quotes` | 🟡 | 20 | `none`, else always “ and ” |
| `border-collapse`, `border-spacing` | ❌ | 174 | |
| `caption-side`, `empty-cells`, `table-layout` | ❌ | < 9 | |

Lengths: `px` (1/16 of the text size), `pt` (1/12), `rem` and `vh` count from the text size of the reader, `em` and `%` from the element. Names, key words and units can be in capitals. Comments can stand anywhere.

The attribute `align` of older books works for paragraphs, headings, blocks and cells, and `<center>`. Each rule of the book is stronger.

Tables have automatic column widths, `<col>` widths, `colspan`, `rowspan`, and a header that repeats on each page (with two or more columns). Limit: narrow columns cut words.

## Selectors

| Selector | | Notes |
|---|---|---|
| Element, class, id, `*` | ✅ | At most 3 classes in one part |
| `A B`, `A > B`, `A + B`, `A ~ B` | ✅ | |
| `[a]`, `=`, `~=`, `\|=`, `^=`, `$=`, `*=` | 🟡 | One for each part. The last three compare up to 16 characters. `epub\|type` works. |
| `:first-child`, `:link` | ✅ | |
| `:not()`, `:has()` | 🟡 | One simple argument |
| `::before`, `::after` | ✅ | One or two colons. At most 27 bytes of text. `display: block` gives it a line of its own. |
| `::first-letter` | ✅ | With `float: left` it is a drop cap of two lines, with an opening quote |
| `:root` | ❌ | 230 books lose nothing: 224 use it only for Apple Books, the others for pointers and the pages of a browser (examined on 2026-12-25). |
| `:nth-child()`, `:last-child`, `:first-of-type` and others | ❌ | 16 books |
| `::first-line` | ❌ | 2 books |
| `:hover`, `:active`, `:visited` | – | They never apply |

A rule with a selector that is not supported is ignored completely, as CSS demands.

## Rules with @

| Rule | | Books | Notes |
|---|---|---|---|
| `@media` | 🟡 | 273 | `all`, `screen`, `not`, `only`. A condition in brackets does not apply. |
| `@supports` | 🟡 | 201 | Only `(display: flex)`, also with `min-height`. The content of others is ignored. |
| `@page` | ❌ | 307 | The reader selects the margins |
| `@font-face` | ❌ | 23 | Fonts inside the book are not used. Counted again on 2026-12-30, of 650 files: 13 books have OTF files, 12 TTF, one is scrambled. The count of 2026-12-23 was 91. The reason for the difference is not known. |
| `@import` | ❌ | 1 | |
| `@namespace`, `@charset` | – | 264 | Not necessary: prefixes work without them |

## Cascade and units

| Topic | | Notes |
|---|---|---|
| Order | ✅ | Built-in sheet, reader's settings, book. `!important` turns the order around, as in CSS. |
| Inheritance, specificity | ✅ | |
| `<style>` and `style=""` | ✅ | |
| `em`, `rem`, `%` | ✅ | |
| `px`, `pt` | ✅ | 16 px and 12 pt are the reader's text size, so they grow with it |
| `vh` | 🟡 | A rough value, for spaces only |
| `cm`, `mm`, `in`, `ex`, `ch`, `vw`, `calc()`, variables | ❌ | The declaration is ignored |
| `inherit`, `initial`, `unset` | ✅ | `inherit` for a property that CSS does not inherit (`margin`) is ignored |

## Elements beyond text

| Element | | Notes |
|---|---|---|
| `<img>`, `<image>` in SVG | ✅ | JPEG (also progressive and CMYK), PNG, GIF (also interlaced). A damaged picture shows its good part, or a frame with a cross. A missing file or another kind (SVG, WebP) shows its `alt` text in brackets. |
| Other SVG drawings | ❌ | Text in a drawing shows as ordinary text |
| `<ruby>` | ✅ | The reading stands above the word, in half the size. A reading wider than 6 letters of the text goes into the text, in brackets. |
| `<math>` | 🟡 | 9 books. In one line: `(a + b)/c`, real small letters for `msub`, `msup` and the limits of sums, `√(x)`, marks on single letters, `mtable` as lines or as `[1 2; 3 4]`. `display="block"` stands in the middle. A sign over β₁, F(x) or ATE stands on one letter, a sign over a word behind it. |
| `<audio>`, `<video>`, scripts | – | |

## Reasons for what is missing

A missing rule needs a reason. "Not done yet" is not a reason. The numbers are from 447 novels (214 of them from Standard Ebooks, SE), and only rules that apply to an element of the book count. 

The rules without a good reason were fixed on 2026-12-23: `vertical-align` with a length, `hyphens: none`, blocks in the middle of a page, `width` and `max-width` with a length, `quotes: none`, negative margins and letter spacing, border styles.

### A limit of the device

| Rule | Novels | Reason |
|---|---|---|
| `@font-face`, `font-family` | 32 and 121 | The X4 can draw the letters of a TTF font since 2026-12-29 (ADR 0010, trial), but fonts inside a book are not connected to it yet. Monospace works. Most of the 121 only ask for `serif` or `sans-serif`, or are pages that Calibre added. |
| `color`, `background` | 194 and 284 | The screen has black, white and two grays. Colors become black on white, so no text can disappear. 212 of the backgrounds are an SE rule that puts white behind an image, for night mode. |
| `font-weight` in steps | 3 | A font file has two weights |
| `position: fixed`, `overflow`, `:hover` | 0-1 | A page has no window and no pointer |

### The effect is there without the rule

| Rule | Novels | Reason |
|---|---|---|
| `text-wrap: pretty` | 214, all SE | `evenLines` does this for all justified text |
| `max-height: 100%`, `100vh` on images | 84 | An image is never higher than the page |
| `height` on other elements | 202 | Mostly `height: 0` on `<hr>` |
| `border-collapse: collapse` | 40 | Cells have no gap between them |
| `display: table-cell`, `table-row` | 21 | Calibre puts it on elements that are table cells already |
| `word-break`, `overflow-wrap` | 5 | A word that is too long is always cut |
| `word-spacing` | 4 | All of them say 0 |
| `@page` | 173 | The page margins belong to the reader (goal 4) |

### Correct to ignore

| Rule | Novels | Reason |
|---|---|---|
| `:root[...]` with `hanging-punctuation` | 214, all SE | A rule for Apple Books only. It needs an attribute that no other reader has. |
| `@media (prefers-color-scheme: dark)` | 212 | There is no dark mode in the book page |
| `@supports (font-size: 0)` | 156, all SE | For screen readers: it changes the text of a title page from `display: none` to a place far outside the page. It is not visible in both cases. |
| `border-radius`, `box-shadow`, `transform` | 72, 3, 3 | Decoration. Most round corners are on the information page of Calibre. |

### Not needed for novels

No novel uses these, or it makes no difference: `:nth-child()`, `:last-child`, `:first-of-type`, `content` with counters or `attr()`, `list-style-image`, `overline`, `table-layout`, `@import`, the units `ex` and `ch`. Two rules are used, with a small effect: `font-variant-numeric: tabular-nums` in tables (8) and `border-spacing` (19).

### Decided

1. **`hyphens: auto` does not turn hyphens on** (170 novels ask for it). Hyphenation is a setting of the reader, off by default (project owner, 2026-12-23).
2. **Hanging punctuation** is not planned: only SE asks for it, and only for Apple Books.
