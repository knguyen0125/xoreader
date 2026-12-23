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
