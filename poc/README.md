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
| The `.cpfont` reader is 2.5 times slower than TTF in layout | 53 s against 20 s for the corpus | Cache the chosen size file for each size, and keep an advance table (CrossPoint keeps one) |
| The book stylesheet reserves 64 KB | Large for the X4 heap | Parse twice (count, then fill), or grow in chunks |
| Forced settings break SE books | See the settings table | Classify paragraphs (Kobalt) before forced overrides |
| Small caps are stored as U+E800 characters in the page text | Search and copy of small-caps text give private-use characters | Keep the source text beside the glyphs (ADR 0001's glyph tokens) |
| Font sizes are fixed | 28 px uses the 29 px file | More built sizes, or the nearest size for the body |
| No top margin at the top of a page | SE's space above chapter titles is lost when a title opens a page | A chapter-start rule, as Kobalt has |
| Whole-pixel advances and kerning | Uneven letter and word spacing at small sizes (see "Open issue") | Fractional pen position (1/16 px) in layout and render |
| `~` sees 3 earlier siblings | Rare selectors can miss | Enough for SE; raise if a corpus needs it |
| `BookCatalog` no longer stores the stylesheet | Callers build it at book open | Store the compound array too |

## Open issue: uneven spacing at small sizes

At `--size 14` (14 px), the letters and the word spaces are uneven. Some words run together, and some words have gaps in them ("Delt aword", "sce ne").

![Line at 14 px with the .cpfont family, enlarged 4 times](images/size14-spacing.png)

Cause:

* Layout and render use whole-pixel advances and whole-pixel kerning. The `Font` interface of FreeInkFont returns `int16_t` pixels.
* The `.cpfont` file stores advances in 1/16 px (12.4) and kerning in 1/16 px (4.4). `CpFont` rounds each value to a whole pixel.
* Each glyph adds a rounding error of up to 0.5 px, and each kerning pair adds another. At 15 px glyphs, this error is a large part of a letter gap. At 28 px, the same error is not visible.
* The word space at the 15 px file is 2.8 px, so one rounding error can almost remove it.
* The 14 px request uses the nearest file, 7 pt (15 px). The text is 7 % larger than asked, but layout and render use the same metrics, so this does not cause the spacing problem.

Proposed fix (not done):

1. Add an optional fractional-metrics interface to the vendored engine: advance and kerning in 1/16 px.
2. Implement the interface in `CpFont` with the values from the file, with no rounding.
3. In `ChapterLayout::measureRange`, add the fractional values and round once for each word.
4. In `PageRenderer::renderText`, keep the pen position in 1/16 px, and round only the position of each glyph.
5. Keep the SDK `Font` interface unchanged. TTF fonts keep the current path.

Open questions:

| Question | Note |
|---|---|
| Is `--size` in px or in pt? | Now px. The `.cpfont` files are named in pt at 150 DPI, and CrossPoint settings use pt. A 14 pt setting is 29 px. |
| Is aa4 the only render mode to tune? | aa4 is the default in `xo-render` and `xo-sim` now. `render-corpus.sh` still renders all three modes for the sample book. |
| Must the fix also cover TTF fonts? | It needs a change to FreeInkFont in the SDK, or a vendored copy of it. |

## Limits

* Simulator only. Memory and speed on the X4 are not measured.
* The probe tests 22 cases from one SE book's CSS. The corpus run proves that all books lay out, not that every page is correct.
* Small caps use the Private Use block from the crosspoint-reader `feat/cpfont-small-caps` branch, not ADR 0001's glyph tokens.
* The extra font sizes use fewer fallback fonts than the crosspoint-reader build (no CJK).
* The xo-sim window was built, but not opened in this run.

## Next steps

1. **X4 bring-up spike**: the same engine on the device, to measure heap, layout time and page-turn time. This is the largest open risk.
2. Fractional advances and kerning for small sizes.
3. Speed up the `.cpfont` reader (a size cache and an advance table).
4. Reduce the book stylesheet reservation.
5. Paragraph classification, then forced settings.
6. ADR 0001 glyph tokens, to replace the Private Use small caps.

## Reproduce

```sh
scripts/build.sh && VARIANT=baseline scripts/build.sh
scripts/build-cpfonts.sh                                   # needs ~/Projects/crosspoint-reader/fonts
python3 tests/se-probe/make_probe_epub.py build/se-probe.epub
build/xo/bin/se-probe --cpfont out/fonts/ND_Bitter_M_SC build/se-probe.epub
VARIANT=xo TAG=cpfont XO_ARGS="--cpfont $PWD/out/fonts/ND_Bitter_M_SC" scripts/render-corpus.sh
scripts/run-sim.sh --cpfont out/fonts/ND_Bitter_M_SC book.epub
```
