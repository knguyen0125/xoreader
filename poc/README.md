# POC: correct CSS and real small caps, end to end in the simulator

* Date: 2026-12-20
* Question: does the XOReader design work end to end? A Standard Ebooks (SE) book goes through an extended FreeInkBook (ADR 0003), reader settings as CSS, and pre-rendered `.cpfont` fonts with real small caps (ADR 0002), and comes out as correct pages.
* Scope: simulator only (480 × 800, `FREEINK_BOOK_SMALL`, the X4 profile). No device.

## Result

**Yes, in the simulator.** With the XOReader engine and the `.cpfont` family, the SE probe passes **22 of 22** checks, against 8 for the FreeInk SDK as it is. All 63 SE-style books lay out with no failed chapter. The main costs are about 13 KB more layout arena, 64 KB reserved for the book stylesheet, and a `.cpfont` reader that is 2.5 times slower than it needs to be. All three are measured and fixable. The X4 itself is not tested.

| | Baseline (SDK, TTF) | XOReader engine, TTF | XOReader engine, `.cpfont` |
|---|---|---|---|
| SE probe | 8 / 22 | 20 / 22 | **22 / 22** |
| Failing checks | 14 (body size, indents, italics, verse, blockquote, alignment, title page, small caps) | 2 (small caps: TTF has no small-cap glyphs) | none |

| Baseline | XOReader, `.cpfont` |
|---|---|
| ![](images/hp-baseline.png) | ![](images/hp-xo-cpfont.png) |
| ![](images/probe-baseline.png) | ![](images/probe-xo-cpfont-p1.png) |
| ![](images/book-w-baseline.png) | ![](images/book-w-xo-cpfont.png) |

## What was built

| Part | Where | Change |
|---|---|---|
| CSS engine | `engine/FreeInkBook/src/css/Css.cpp`, `include/css/Css.h` | Compound selectors (tag, `#id`, classes, `[attr]`, `:first-child`) with descendant, `>`, `+` and `~` combinators. A cascade with origins (built-in < user < book), `!important`, specificity and source order. |
| Matching context | `engine/FreeInkBook/src/layout/ChapterLayout.cpp` | No document tree: a stack of open elements plus the last 3 earlier siblings at each depth |
| Built-in styles | `builtInStylesheet()` in `Css.cpp` | The tag defaults as a CSS sheet. `blockquote` is no longer italic. |
| Layout properties | `ChapterLayout.cpp` | `display: block` and `none`; left insets (margin + padding) that add up through containers; negative `text-indent`; `hr` rules; off-screen `position` as hidden; margins of empty containers carried to the next paragraph |
| Text | `ChapterLayout.cpp` | U+FEFF and U+2060 take no space; no leading space after `<br>`; small caps map letters to the font's small-caps block |
| Reader settings | `sim/core/reader.cpp` | Alignment, indent and paragraph spacing become a user-origin stylesheet. A trailing `!` forces a setting with `!important`. |
| `.cpfont` reader | `engine/font/CpFont.cpp` | Reads `.cpfont` v4 through the SDK's `RasterFont` interface. FreeInkFont is unchanged. |
| Fonts | `scripts/build-cpfonts.sh` | `ND_Bitter_M_SC` at 12 sizes (6–27 pt), built with the crosspoint-reader font pipeline |

The engine change is 1,295 lines added and 296 removed against the vendored copy (`git diff 93c724f -- engine`).

## Reader settings as CSS

The probe with the `.cpfont` family and different settings:

| Setting | Checks | Failing checks | Meaning |
|---|---|---|---|
| default (`justify`) | 22 / 22 | — | The setting applies where SE is silent. SE wins where it sets alignment. |
| `--align left` | 21 | `body-justified` | As asked |
| `--align justify!` (forced) | 20 | `subtitle-centered`, `signature-right` | Forcing overrides SE's centered and right-aligned text |
| `--indent 2` | 22 | — | SE sets its own indent, so the book wins |
| `--indent 2!` (forced) | 19 | `indent-after-heading`, `indent-after-hr`, `subtitle-centered` | Forcing adds indents where SE removes them, and moves the centered subtitle |

A normal-strength setting is safe. A forced setting breaks books, which is why Kobalt classifies paragraphs before it overrides them. Forced settings need that classification before they ship.

## Corpus: 63 SE-style books

| | Baseline | XOReader, TTF | XOReader, `.cpfont` |
|---|---|---|---|
| Chapters (failed) | 2,841 (0) | 2,841 (0) | 2,841 (0) |
| Pages | 51,553 | 97,223 | 105,971 |
| Host layout time, all books | 21.2 s | 20.2 s | 53.3 s |
| Slowest chapter (host) | 156 ms | 156 ms | 404 ms |
| Layout arena peak | 95.3 KB | 108.6 KB | 108.6 KB |
| Book arena peak, max | 139.5 KB | 139.5 KB | 139.5 KB |

Notes:

* The page count nearly doubles because the body text is now its correct size (28 px, not 18 px). `.cpfont` adds more pages, because 28 px uses the nearest built size, 14 pt (29 px).
* The times are host times. Only the relative change matters.

## Memory

| Item | Size (SMALL profile) | Note |
|---|---|---|
| CSS matching context | About 4.9 KB | 64 elements × 76 B (16 levels + 3 siblings each), plus counters |
| Built-in stylesheet | About 6 KB | 48 rules × 64 B + 96 compounds × 32 B, from the layout arena |
| Chapter `<style>` stylesheet | About 16 KB | 128 rules + 256 compounds (the SDK version reserved 512 smaller rules) |
| Book stylesheet | **64 KB reserved** | 512 rules + 1,024 compounds, whatever the book uses. SE books use about 100 rules. |
| Layout arena peak | 108.6 KB (+13.3 KB) | Measured over the corpus |

## Findings

| Finding | Effect | Fix |
|---|---|---|
| The `.cpfont` reader is slower than TTF in layout | 35.8 s against 21.9 s for the corpus (was 53 s before the update) | Cache the chosen size file for each size, and keep an advance table (CrossPoint keeps one) |
| The book stylesheet reserves 64 KB | Large for the X4 heap | Parse twice (count, then fill), or grow in chunks |
| Forced settings break SE books | See the settings table | Classify paragraphs (Kobalt) before forced overrides |
| Small caps are stored as U+E800 characters in the page text | Search and copy of small-caps text give private-use characters | Keep the source text beside the glyphs (ADR 0001's glyph tokens) |
| Font sizes are fixed | Only the 12 built sizes are exact | `--size` is in pt now, so the setting matches a built file. Other sizes use the nearest file, with a warning. |
| No top margin at the top of a page | SE's space above chapter titles is lost when a title opens a page | A chapter-start rule, as Kobalt has |
| Whole-pixel advances and kerning | Uneven letter and word spacing at small sizes | **Fixed**: 1/16 px advances in layout and render (see "Update") |
| `~` sees 3 earlier siblings | Rare selectors can miss | Enough for SE; raise if a corpus needs it |
| `BookCatalog` no longer stores the stylesheet | Callers build it at book open | Store the compound array too |

## Update: decisions and the spacing fix

Human made three decisions after the first report:

| Decision | Change |
|---|---|
| `--size` is in pt | pt at 150 DPI, as the `.cpfont` file names and CrossPoint. Default 14 pt (29 px). A size with no built file uses the nearest file and prints a warning. |
| aa4 is the only render mode | `bw` and `freeink-dither` are removed from `Reader`, `xo-render`, `xo-sim` and `render-corpus.sh`. PNG files are now in the book folder, with no mode subfolder. |
| The XOReader build uses `.cpfont`, not TTF | The default family is `out/fonts/ND_Bitter_M_SC`. Only the baseline build reads TTF. |

### Uneven spacing at small sizes (fixed)

At 7 pt (the 15 px file), the letter and word spacing was uneven. Some words ran together, and some words had gaps in them ("Delt aword", "sce ne").

| Before: whole-pixel advances | After: 1/16 px advances |
|---|---|
| ![Line at 7 pt before the fix, enlarged 4 times](images/size14-spacing.png) | ![Line at 7 pt after the fix, enlarged 4 times](images/size7-spacing-fixed.png) |

Cause:

* Layout and render used whole-pixel advances and kerning, because the `Font` interface of FreeInkFont returns `int16_t` pixels.
* The `.cpfont` file stores advances in 1/16 px (12.4) and kerning in 1/16 px (4.4). `CpFont` rounded each value.
* Each glyph added a rounding error of up to 0.5 px, and each kerning pair added another. At 15 px glyphs, this error is a large part of a letter gap.

Fix (`engine/FreeInkBook/include/text/FineMetrics.h`):

* `FineMetrics` is an optional interface for advance and kerning in 1/16 px. `CpFont` implements it with the values from the file.
* Layout adds 1/16 px widths and rounds once for each run (`measureRange`, the line loop and `emitSeg`).
* The renderer keeps the pen position in 1/16 px and rounds only the position of each glyph.
* The SDK `Font` interface does not change. `kLayoutRevision` is 1002.

Remaining at 7 pt: word spaces look narrow. The space is 2.8 px, and the hinted and darkened glyph bitmaps are wider than their advance (for example `a`: 8 px wide, 8.06 px advance, 1 px left offset). This comes from the font build, not from layout.

### Later changes

| Change | Note |
|---|---|
| Hyphenation is off by default | `--hyphenate` turns it on. `--no-hyphenate` stays. The probe passes 22 of 22 with and without hyphenation. |
| `text-transform: uppercase`, `lowercase`, `none` | SE's compatible build writes `all-small-caps` as `small-caps` + `text-transform: lowercase`. Before this change, "AD" and acronyms stayed in full capitals. |
| Superscript raise and size | Raised by a third of the paragraph size (about 10 px at 14 pt), not of the superscript's own size (about 4 px). `sup` and `sub` are 0.75 em, not 0.5 em, so "st" in "1st" reaches the top of the digit. |
| Old-style figures and fractions | `scripts/figure_blocks.py` wraps the crosspoint-reader font build and adds Bitter's `onum`, `numr` and `dnom` digits at U+EB00–U+EB29 (header flag 0x0004). The engine reads `font-variant-numeric` and maps digits around a fraction slash (U+2044). Bitter has superior figures (`sups`) only for digits, so `<sup>` keeps the scaled glyphs. |
| Right margins and centered blocks | Blocks get a right inset (blockquotes and letters have their 2.5 em right margin). A block with a % `width` or `max-width` and auto side margins is centered (SE dedication and epigraph pages). |
| Top margin at a chapter start | The CSS top margin of the first block of a chapter file stays (SE chapter titles, epigraph, half title and part pages). A % `margin-top` is a share of the text width. Before, every page started at the top edge. |
| List markers and table columns | Hanging list markers (`list-style-type`: disc, circle, square, decimal, roman, alpha, none; `ol start`). Tables: a pre-pass measures the columns of chapters with tables; cells sit side by side with automatic widths, including SE drama. No `colspan` or `rowspan`. |
| Table borders | CSS borders on tables and cells draw as single (collapsed) solid lines, also across page breaks. Drama tables have no border CSS, so they stay without lines. |
| Whole tables, repeated headers | A table that fits on one page is not split (estimated height from the pre-pass); rows are not split; `<thead>` rows repeat on continued pages (reader option, on by default). |
| ff, ffi and ffl ligatures | `scripts/figure_blocks.py` maps Bitter's ligature glyphs, which have no codepoint, to U+FB00, U+FB03 and U+FB04. The engine needs no change. |
| Feature test book | `tests/se-features/` has a test for each SE pattern and a checklist with the results. |

Corpus at 14 pt with these changes: 2,841 chapters (0 failed), 109,788 pages, 33.0 s host layout time, layout arena peak 121.1 KB (the CSS declaration, the table pre-pass, 32 more page image slots and the header copy add about 12 KB since the first POC run). The probe has 28 checks (old-style figures, list markers, table columns, table borders, the repeated table header and the ffi ligature added) and passes all of them at 7 and 14 pt.

### Results after the update

SE probe, XOReader engine with `.cpfont`:

| Size | Checks | Note |
|---|---|---|
| 7 pt | 22 / 22 | |
| 10 pt | 22 / 22 | |
| 14 pt (default) | 22 / 22 | |
| 20 pt | 22 / 22 | The verse check now accepts a page break between the two lines |
| 27 pt | 20 / 22 | Probe limit: at 56 px, the letter block is so narrow that words break without hyphens, and the probe cannot find the marker words |

Corpus, 63 books at 14 pt (29 px), aa4:

| | Baseline (SDK, TTF) | XOReader, `.cpfont`, 1/16 px |
|---|---|---|
| Chapters (failed) | 2,841 (0) | 2,841 (0) |
| Pages | 56,525 | 105,423 |
| Host layout time, all books | 21.9 s | 35.8 s |
| Slowest chapter (host) | 176 ms | 260 ms |
| Layout arena peak | 95.3 KB | 108.6 KB |
| Book arena peak, max | 139.5 KB | 139.5 KB |

Note: the `.cpfont` reader still has no size cache or advance table. It is 1.6 times slower than the baseline on the host, down from 2.5 times.

## Limits

* Simulator only. Memory and speed on the X4 are not measured.
* The probe tests 22 cases from one SE book's CSS. The corpus run proves that all books lay out, not that every page is correct.
* Small caps use the Private Use block from the crosspoint-reader `feat/cpfont-small-caps` branch, not ADR 0001's glyph tokens.
* The extra font sizes use fewer fallback fonts than the crosspoint-reader build (no CJK).
* The xo-sim window was built, but not opened in this run.
* The tables in "Result" and "Corpus" are from the first run (28 px body, three render modes, whole-pixel advances). "Update" has the current numbers.

## Next steps

1. **X4 bring-up spike**: the same engine on the device, to measure heap, layout time and page-turn time. This is the largest open risk.
2. Speed up the `.cpfont` reader (a size cache and an advance table).
3. Reduce the book stylesheet reservation.
4. Paragraph classification, then forced settings.
5. ADR 0001 glyph tokens, to replace the Private Use small caps.

## Reproduce

```sh
scripts/build.sh && VARIANT=baseline scripts/build.sh
scripts/build-cpfonts.sh                                   # needs ~/Projects/crosspoint-reader/fonts
python3 tests/se-probe/make_probe_epub.py build/se-probe.epub
build/xo/bin/se-probe --size 14 build/se-probe.epub          # --size is in pt
VARIANT=baseline scripts/render-corpus.sh && VARIANT=xo scripts/render-corpus.sh
scripts/run-sim.sh --size 14 book.epub
```
