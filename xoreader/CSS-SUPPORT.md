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
| `font` | 🟡 | 27 | Style, weight, small caps, size and line height. The family is ignored. |
| `font-family` | ❌ | 275 | The reader selects the family |
| `line-height` | ✅ | 499 | At least half the text size, at most half a page. The reader's line spacing wins over it. |
| `letter-spacing` | 🟡 | 50 | 0 to 1 em. Negative values count as 0. |
| `word-spacing` | ❌ | < 9 | The reader has a setting |
| `text-align` | ✅ | 594 | `left`, `right`, `center`, `justify`, `start`, `end`. Justified headings are set left. |
| `text-indent` | ✅ | 570 | Negative too. Limited so that no letter leaves the page. |
| `text-transform` | ✅ | 248 | `uppercase`, `lowercase`, `capitalize` |
| `text-decoration` | 🟡 | 255 | `underline`, `line-through`. Not: `overline`, line styles. |
| `vertical-align` | 🟡 | 453 | Text: `super`, `sub`. Images in a line: also `middle`, `top`, `bottom` and lengths. A length has no effect on text. |
| `white-space` | ✅ | 272 | `pre`, `nowrap`, `pre-wrap`, `pre-line`. A long line of `pre` wraps, because a page cannot scroll. |
| `hyphens` | ❌ | 287 | The reader has a setting (English only) |
| `word-break`, `overflow-wrap` | ❌ | 26 | A word that is too long is always cut |
| `text-wrap`, `hanging-punctuation` | ❌ | 224 | |
| `visibility` | ✅ | 28 | `hidden` keeps its space |
| `color` | – | 380 | Text is black |
| `direction` | – | < 9 | Right-to-left text shows in its correct order, the property is ignored |

## Blocks and pages

| Property | | Books | Notes |
|---|---|---|---|
| `margin` and its four sides | 🟡 | 592 | Margins collapse as in CSS. Negative: only at the left. Large side margins are limited: the text keeps a width of 8 em. |
| `padding` and its four sides | ✅ | 485 | |
| `border` and its parts | 🟡 | 488 | Width and sides. Every style is a solid black line. |
| `width` | 🟡 | 546 | Images, table columns, floats, and blocks with a % |
| `max-width` | 🟡 | 351 | Only % |
| `height` | 🟡 | 493 | Images only |
| `max-height`, `min-height`, `min-width` | ❌ | 139 | An image is never higher than the page |
| `display` | 🟡 | 558 | `none`, `block`, `inline`, `inline-block`, `list-item`. `flex` and `grid` are blocks. The table values are ignored: only table elements make a table. |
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
| `quotes` | ❌ | 20 | Always “ and ” |
| `border-collapse`, `border-spacing` | ❌ | 174 | |
| `caption-side`, `empty-cells`, `table-layout` | ❌ | < 9 | |

Tables have automatic column widths, `<col>` widths, `colspan`, `rowspan`, and a header that repeats on each page (with two or more columns). Limit: narrow columns cut words.

## Selectors

| Selector | | Notes |
|---|---|---|
| Element, class, id, `*` | ✅ | At most 3 classes in one part |
| `A B`, `A > B`, `A + B`, `A ~ B` | ✅ | |
| `[a]`, `=`, `~=`, `\|=`, `^=`, `$=`, `*=` | 🟡 | One for each part. The last three compare up to 16 characters. `epub\|type` works. |
| `:first-child`, `:link` | ✅ | |
| `:not()`, `:has()` | 🟡 | One simple argument |
| `::before`, `::after` | ✅ | One or two colons |
| `::first-letter` | ✅ | With `float: left` it is a drop cap of two lines, with an opening quote |
| `:root` | ❌ | 230 books. What they lose is not examined. |
| `:nth-child()`, `:last-child`, `:first-of-type` and others | ❌ | 16 books |
| `::first-line` | ❌ | 2 books |
| `:hover`, `:active`, `:visited` | – | They never apply |

A rule with a selector that is not supported is ignored completely, as CSS demands.

## Rules with @

| Rule | | Books | Notes |
|---|---|---|---|
| `@media` | 🟡 | 273 | `all`, `screen`, `not`, `only`. A condition in brackets does not apply. |
| `@supports` | ❌ | 201 | Its content is ignored |
| `@page` | ❌ | 307 | The reader selects the margins |
| `@font-face` | ❌ | 91 | Fonts inside the book are not used |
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
| `inherit`, `initial` | ❌ | The declaration is ignored, so inherited properties keep their value |

## Elements beyond text

| Element | | Notes |
|---|---|---|
| `<img>`, `<image>` in SVG | ✅ | JPEG, PNG, GIF (not interlaced) |
| Other SVG drawings | ❌ | Text in a drawing shows as ordinary text |
| `<ruby>` | 🟡 | The reading stands after the word, not above it |
| `<math>` | ❌ | 8 books. The letters show in one line. |
| `<audio>`, `<video>`, scripts | – | |

## Reasons for what is missing

A missing rule needs a reason. "Not done yet" is not a reason. The numbers are from 447 novels (214 of them from Standard Ebooks, SE), and only rules that apply to an element of the book count. The state is a proposal of 2026-12-23, to be discussed.

### No good reason: to be fixed

| Rule | Novels | What the reader sees today |
|---|---|---|
| `vertical-align` with a length on text (`35%`, `0.4em`) | 5 | **Wrong:** a note number stands low, not high. The rule removes the raise of `<sup>` and puts nothing in its place. |
| `hyphens: none` | 141 with it on headings | When the reader turns hyphenation on, headings and names get hyphens that the book forbids |
| `hyphens: auto` | 170 | See "To be decided" |
| `display: flex` with `justify-content: center` and `min-height`, in `@supports` | 63, all SE | A dedication or an epigraph stands at the top, not in the middle of its page |
| `max-width` and `width` with a length on a block | 4 and 35 | A narrow block is as wide as the page |
| `quotes: none` | 2 | Quotation marks that the book does not want |
| `margin-top`, `margin-bottom` below zero | 8 and 6 | Lines that belong together are too far apart |
| `letter-spacing` below zero | 2 | A long dash has gaps |
| `border-style: dotted`, `dashed`, `double` | 9 | A single black line. The shape is wrong, the place is right. |

### A limit of the device

| Rule | Novels | Reason |
|---|---|---|
| `@font-face`, `font-family` | 32 and 121 | The X4 cannot turn an outline into pixels while it reads: one new letter needs 10-23 KB of memory. It would need a conversion on a computer. Most of the 121 only ask for `serif` or `sans-serif`, or are pages that Calibre added. |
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

### To be decided

1. **`hyphens: auto`.** 170 novels ask for hyphenation. The default of the reader is "off" (decision of the project owner). By goal 4, the default should follow the book. Languages other than English have no patterns.
2. **Hanging punctuation.** It is a sign of good typography, but only SE asks for it, and only for Apple Books.
