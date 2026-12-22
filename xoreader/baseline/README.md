# Baseline: FreeInk SDK as it is

Note: this record is from 2026-12-20, before `--size` changed to pt and before the `bw` and `freeink-dither` modes were removed. The record used a 28 px body and three render modes. The current tools use pt and aa4 only.

This folder records how the FreeInk SDK renders books with no XOReader changes. Later work is measured against it.

* Date: 2026-12-20
* FreeInk SDK: `3b5b9b6` (2026-12-18), submodule `freeink-sdk/`
* Engine: FreeInkBook, profile `FREEINK_BOOK_SMALL` (the X4 profile)
* Font: Bitter Medium, Bold, Medium Italic, Bold Italic (TTF), through FreeInkFont `TtfFont` (stb_truetype)
* Page: 480 × 800 portrait, FreeInkBook default margins (24, 24, 20, 20 px), body 28 px (about 14 pt at 150 DPI), justified, en-US hyphenation

## Result

FreeInkBook reads and lays out every book in the corpus without an error, and it is fast. But it applies Standard Ebooks (SE) CSS wrongly in ways a reader sees on every page: the body text is 67 % of its size, no paragraph has an indent, and verse is bold italic. The cause of most failures is one design choice: FreeInkBook's CSS matches only the last part of a selector.

## SE probe: 8 of 21 checks pass

`tests/se-probe` builds a small EPUB in SE markup with SE's `core.css`, and checks FreeInkBook's page records (position, size and style of each text run). Full table: [se-probe-results.md](se-probe-results.md).

| Check | Result | Cause |
|---|---|---|
| Body text size | **Fail**: 18 px, not 28 px | `hgroup > h5 + p { font-size: .67em }` is applied to every `p` |
| Indent of body paragraphs | **Fail**: no indent | `hgroup > p { text-indent: 0 }` is applied to every `p` |
| No indent after a heading, after `hr`, after a salutation | Pass, **by accident** | No paragraph has an indent |
| Heading `h2`: centered, bold | Pass | |
| Subtitle in `hgroup`: centered, 1.17 em, small caps | **Fail** (3 checks) | The `p` does not take the `hgroup` alignment; no `+` selector; no small caps in the engine |
| `<b>`: regular weight | Pass, **by accident** | `b, strong { font-weight: normal }` is applied to every `b` |
| `<b>`: small caps | **Fail** | No small caps in the engine |
| `<i>`: italic | **Fail**: upright | `blockquote cite i { font-style: normal }` is applied to every `i` |
| `i > em`: upright | Pass, **by accident** | Every `i` is upright |
| Verse: no blank line after each line | Pass | `display: block` on `span` is ignored, so `<br>` is a normal line break |
| Verse: hanging indent | **Fail** | `display: block`, `padding-left` and a negative `text-indent` on `span` are not applied |
| Verse: regular weight | **Fail**: bold | `hgroup > p.first-child { font-weight: bold }` is applied to every `p.first-child` |
| `blockquote`: upright | **Fail**: italic | FreeInkBook's built-in style makes every `blockquote` italic (`ChapterLayout.cpp:554–557`). Browsers do not. |
| `blockquote`: indented 2.5 em | **Fail**: no indent | Not found |
| Letter signature: right-aligned | **Fail** | `footer { text-align: right }` does not reach the `p` inside |
| Title-page text hidden | **Fail**: shown | `position` is not supported |

![SE probe, chapter 1](images/se-probe-ch001-aa4.png)

## Corpus: 63 SE-style books

`scripts/render-corpus.sh` over `~/books/dist` (compatible builds). Full table: [corpus-summary.md](corpus-summary.md).

| Measure | Value |
|---|---|
| Books, chapters, pages | 63 books, 2,841 chapters, 51,553 pages |
| Failed chapters | 0 |
| Layout time on the computer | 22.9 s for all books; median 0.47 ms per page; slowest chapter 195 ms |
| Layout arena peak | About 95 KB (median and maximum) |
| Book arena peak | 139 KB maximum (`the longest book`, 642 chapters); 3 books above 100 KB |

Note: the computer is much faster than the X4's 160 MHz ESP32-C3. The times show relative cost only. The arena sizes are the same on the device, because the arena sizes do not depend on the CPU.

## Other findings

| Finding | Evidence |
|---|---|
| A wide gap before every ellipsis and some em dashes | SE writes U+FEFF (zero-width no-break space) there. Bitter has no glyph for it, and FreeInkBook draws the missing glyph as a gap instead of treating it as zero-width. See the Vietnamese page below. |
| A leading space at the start of verse lines | The white space after `<br/>` in the source is not collapsed at the start of the new line |
| The scene break `hr` shows as a gap, with no rule | SE draws `hr` as a 25 % rule (`border-top: 1px solid`) |
| Book arena above the documented 64 KB for large books | 139 KB for a 642-chapter book. The X4 budget for it is not set yet. |
| Glyph-cache sizes differ between files in a SMALL build (FreeInk issue) | FreeInkBook's `render/TtfFont.h` sets 256/64 slots for its own includers, but `TtfFont.cpp` includes FreeInkFont's header directly and gets 512/128. `scripts/build.sh` passes the same values to every file. The FreeInk host tests build the same way, so the issue is probably also in their SMALL build. Not reported upstream yet. |
| Vietnamese diacritics render correctly | Bitter covers Vietnamese, and the text is precomposed (NFC) |

| Book H, chapter I: 4-level anti-aliasing | FreeInk 1-bit dither | Vietnamese (Book W, chapter 2) |
|---|---|---|
| ![](images/hp-ch003-p000-aa4.png) | ![](images/hp-ch003-p000-freeink-dither.png) | ![](images/book-w-ch004-p000-aa4.png) |

## Render modes

| Mode | What it shows |
|---|---|
| `aa4` | FreeInkBook's 8-bit gray output, quantized to the X4's 4 levels with CrossPoint's `--darken-aa` thresholds: the page after the B/W refresh and the gray refresh |
| `bw` | The same quantization, with every non-white level drawn black: the page after the B/W refresh only |
| `freeink-dither` | FreeInkBook's own 1-bit output with ordered dithering (`Mono1Dithered`), its default for 1-bit Xteink panels |

## Limits of this baseline

* It runs on a computer, not on the X4. Times are not X4 times.
* The SE probe tests 21 cases from one SE book's CSS. Other books use other rules.
* The 4-level anti-aliasing is a simulation of the X4's two-pass refresh, not a capture of the panel.
* The `xo-sim` window was built and its rendering path was tested with `--smoke`, but the window itself was not opened in this run.

## Reproduce

```sh
git submodule update --init
VARIANT=baseline scripts/build.sh                    # build/baseline/bin: xo-render, xo-sim, se-probe
python3 tests/se-probe/make_probe_epub.py build/se-probe.epub
build/baseline/bin/se-probe build/se-probe.epub      # writes out/se-probe/results.md
VARIANT=baseline scripts/render-corpus.sh            # writes out/corpus-baseline/summary.md
VARIANT=baseline scripts/run-sim.sh book.epub        # opens the window
```
