# CLAUDE.md — XOReader

This file tells a new agent (or person) what XOReader is, what is done, how to build and test it, and the pitfalls found so far.

**Rule: this repository is public.** Names of books, private links, text or pictures of books do not go into files or commit messages. Use the names Book V, Book N and so on; `xoreader/NOTES.local.md` (not in git) says which books they are.

**Rule: keep this file current.** When a change adds a feature, a measurement, a pitfall or an open task, update the matching section in the same commit. The same goes for `xoreader/CSS-SUPPORT.md` (a CSS property or selector), `xoreader/FILE-FORMATS.md` (a file of the cache or a font) and the known gaps in `xoreader/GOALS.md`. A feature that CrossPoint does not have also goes into `xoreader/FEATURES.md`. Update the "Last updated" line.

Last updated: 2026-12-31 (on the branch `xoreader-ui`: the look of the menus as in the design, signs of a bookmark; on the branch `xoreader-ttf`: a fast start with many fonts, equal heights and even distances of letters; the reader menu with named tiles; lists for "Book's Style" in Text Settings; all 19 scripts in one book; notes with the fonts of all scripts, no lost press in the word selection; any TTF font that somebody copies; vertical lines, Chinese characters of each region; a font for each script; TTF and OTF fonts, weights of variable fonts; Library with progress, the next book of a series; formulas, progressive and CMYK pictures; Arabic, Persian, Urdu; Hebrew; page faults: kerning between elements, CSS comments, px lengths, column widths, `align`; Library with authors and series, Edit Details; defaults of KOReader, monospace for code, lines without gaps, font files in one piece, faster open; hyphenation by language, ruby, small capitals in Noto Sans; CSS 2.1 for text and pages, even lines, GIF, damaged chapters, stress test with a library of 632 books; font builder).

## 1. What XOReader is

XOReader is a custom firmware for Xteink-class e-readers that focuses on typography. The purpose: the reader forgets the device and stays in the book. Waits and surprises break that. The test for a page: KOReader lays it out the same way. The distant goal: other people use it too. **`xoreader/GOALS.md` has the four goals (faithful, delightful, no surprises, customizable), what makes each one possible, and the known gaps: read it before a design decision.** `xoreader/README.md` has the design principles, `xoreader/CSS-SUPPORT.md` the CSS that works and the reasons for what is missing, `xoreader/FILE-FORMATS.md` the files that the engine writes.

**One repository, two parts.** It is a clone of CrossPoint (branch `xoreader-engine`; remote `origin`: Human's public fork `knguyen0125/xoreader`, first push on 2026-12-22; push only after Human's approval), with everything of XOReader's own in the folder `xoreader/`.

| Part | Rules |
|---|---|
| `xoreader/`: engine, reader core, host tools, tests, decisions, X4 scripts | **Uses no CrossPoint code**, because XOReader becomes a standalone firmware later. `xoreader/test.sh` checks the includes. CrossPoint's formatter leaves the folder alone (`.clang-format`). |
| `src/`, `lib/`, `freeink-sdk/` and the rest: CrossPoint, with XOReader's changes inside `#if XO_ENGINE` | Keep the changes small, so that CrossPoint updates (`git merge upstream/develop`) stay easy. New screens are in files of their own (`Xo*.cpp`). |

`AGENTS.md` is CrossPoint's guide, unchanged. Its technical rules (HAL, activities, memory, translations) are a good reference for work in `src/` and `lib/`. Its process rules (handoff, four reviews, pull requests) are for contributions to CrossPoint, not for XOReader.

The engine was in the repository `crosspoint-plugin` until 2026-12-22. Its history is part of this repository now. The old folder was deleted on 2026-12-24. Its complete history is in `xoreader/out/git-backup/crosspoint-plugin-2026-12-22.bundle` on Human's Mac (`git clone FILE FOLDER`). Restore points: the tags `v0.1.0-night-100kb` and `before-one-repo` in both old repositories (now in the backup files). The history was cleaned on 2026-12-22 (names of books, private links, pictures of book pages): all commits have new numbers. The old ones are only on Human's Mac, in these tags and in `xoreader/out/git-backup/`. **Never push tags or all branches: push only the branch `xoreader-engine`.** The old test firmware for the X4 (the "spike"), the baseline build with the unchanged SDK engine and the POC report are only in the history (`git show bb3c4100:device/x4-spike/README.md`).

Paths below are relative to `xoreader/`, but `src/...`, `lib/...` and `platformio.ini` are CrossPoint's.

| Item | Where |
|---|---|
| Book engine | `engine/FreeInkBook/` (FreeInkBook copied from freeink-sdk `3b5b9b6`, then changed by XOReader) |
| FreeInk SDK (do not change) | `../freeink-sdk/` (git submodule, the version that CrossPoint uses); the engine takes only FreeInkFont from it |
| `.cpfont` reader (2-bit pre-rendered glyphs, small caps, kerning classes) | `engine/font/CpFont.{h,cpp}` |
| TTF and OTF fonts (trial, ADR 0010): index, letters that are drawn once, weights; `raster/` is from Witch Reader | `engine/ttf/`, firmware part `../src/activities/reader/XoTtfFont.{h,cpp}`, test `tests/ttf/run.sh` |
| Reader core (book open, layout cache, page drawing) | `sim/core/reader.{h,cpp}`, `sim/core/book_index.{h,cpp}` (the index of a book) |
| Host tools: `xo-render`, `xo-sim`, `se-probe`, `xo-check` | `sim/` |
| Library (names, details, corrections, sorted lists) | `../lib/XoLibrary/`, screens `../src/activities/library/Xo*`, test `../test/xo_library/run.sh` |
| Firmware part | `src/activities/reader/Xo*.{h,cpp}`, `EpubReaderActivity.cpp` (`renderBookXo`, `prepareXo`), `env:xoreader` in `platformio.ini` |
| Font builder (TypeScript: a page with a preview, and a command line; it downloads the sources) | `fonts/` (`fonts/README.md`) |
| The engine for a browser (the preview of the font builder) | `sim/web/`, `scripts/build-web.sh` |
| Decisions (ADRs) | `decisions/` |
| Report of the night of 2026-12-22 (memory, speed, endnotes, dictionary), for people | link in `xoreader/NOTES.local.md` |
| Test books | `tests/se-probe/` (28 CSS checks), `tests/se-features/` (feature book with a checklist), `tests/css21/make.py` with "Expected" lines; `test.sh` builds it), `tests/dropcaps/make.py` (every kind of drop cap, to look at; not in `test.sh`) |
| X4 flash backups and device logs | `out/x4-backup/` (not in git) |

## 2. Status

### Done

| Area | State |
|---|---|
| CSS | Selectors and cascade origins, `:not()`, `:has()` (chapter pre-pass), `[attr^= $= *=]`, `::first-letter` drop caps, `letter-spacing`, `line-height` (book CSS followed; the reader's `--line-height` overrides), % `text-indent`, negative margins, `visibility`. Settings are a user-origin stylesheet. `text-transform`, `sup`/`sub` at 0.75 em, centered blocks, insets, % top margins, lists, tables (borders, whole rows, repeated `thead`), `!important` stored apart. The built-in sheet is in flash (`BuiltInSheet.inc`). |
| Defaults (2026-12-24) | The built-in sheet has the values of KOReader's `epub.css` (headings, quotes, `dl`, an indent and no gap for `<p>`). `initial`, `inherit` and `unset` work (`CssDecl::resets`). A paragraph with more than one line has a line height of at least 106 %; in a heading the letters are measured (`leastLineHeight`). |
| Code (2026-12-24) | `pre`, `code`, `tt`, `kbd`, `samp` and `font-family: monospace` have monospace letters: Noto Sans Mono, 70 % wide, in the XO fonts at U+EC00 (`text/MonoBlock.h`). The run keeps its ASCII text and has the style `kStyleMono`; `CpFont` and the renderer take the other letters. Fonts without the block, also the built-in Noto Sans: as before. |
| CSS 2.1 for text and pages (2026-12-23) | `white-space` (code blocks, tabs), page breaks (`before`, `after`, `inside`, orphans, widows; a heading stays with its text), `::before`/`::after` with text (27 bytes, also on a line of its own with `display: block`) and quotes, `@media`, `font` shorthand, `line-through`, `capitalize`, `list-style-position`, borders and padding of blocks, `colspan`/`rowspan`, automatic table columns, `vertical-align` of images, floats (images, and blocks with a width), `clear`. Not in scope (Human's decision): `position: fixed`, `z-index`, `clip`, scroll areas, colors, RTL properties. |
| Images in text | A small image (at most 3 lines high, 70 % of the width) stays in its line; formulas in technical books. One CSS pixel is 1/16 of the text size, for images too. Larger images are interpolated. Types: JPEG, PNG, GIF. Progressive, CMYK and multi-scan JPEG files go through `render/JpegScans` (below); interlaced PNG and GIF files are decoded several times, a part of the rows each time (`RowBand`). A zipped JPEG is read directly from the book (unzip in the lent block, decoder in a block of its own); PNG and GIF files are unpacked to the card first. A photo shown at half its size or less is decoded small (`block_idct_small`). |
| JPEG files that TJpgDec does not read (2026-12-25) | `JpegScans` reads all scans of the file at the same time, each at its own position, one row of blocks after the other. So the complete picture never needs memory: 20 to 48 KB of the lent block. The file must be unpacked first. Before, progressive files showed 1/8 of their sharpness (1,265 pictures in 40 of 643 books), and CMYK files nothing. |
| Time of such pictures on the X4 | Test book, 800 x 500 to 1100 x 900 pixels: five pictures (progressive, CMYK, interlaced) in about 40 s, all in the background except the first, which showed 1 s after its page. Lowest free memory 51 KB. |
| Pictures that cannot be shown (2026-12-25) | A frame with a cross (`ensureImageLevels`), or the `alt` text in brackets when the file is missing or of another kind (`startImage`). |
| Formulas (2026-12-25) | MathML in one line (Human: "way A"): `layout/MathText.h` has the names and signs, `mathBefore` to `mathAccent` in the layout place them. Brackets go into the text first, and out again when the part has only one item (`mathNoBracket`). A sign over β₁, F(x) or ATE goes into the text on one letter (`mathInsert`). A generated character has no place (`gen_`). Test: `tests/formulas.py` (what a reader sees, and random formulas). |
| Lines | Justified text always has an even right edge, also when a line gets wide gaps (Human, 2026-12-23). `evenLines` chooses all breaks of a paragraph together, for the smallest sum of gaps (3 % more layout time on the Mac; `Options::evenLines`). A heading with a word wider than the line gets smaller letters. |
| Hyphenation (2026-12-23) | `src/text/Languages.cpp` in the engine selects the patterns by the language of the book: en (US and GB), de, fr, es, it, pt, nl, sv, da, nb, fi, pl, ru, uk. None for other languages: Vietnamese got wrong English hyphens before. `tools/hyphc.py` makes the files in `src/text/hyph/` (608 KB in flash, equal parts of the tree stored once; licenses in `LICENSES.md` there). An independent program gave the same hyphens for 60,207 words. CrossPoint's own patterns are not in the firmware (`LanguageRegistry.cpp`). |
| Ruby (2026-12-23) | A paragraph can have any number of readings: nearly full tables send the complete lines to the page. The reading is a run above its base (`placeRuby`), with a place in the source. A wide reading gets space from a filler (an `Inline` with hash 0). A reading that has no place goes into the text in brackets: none is lost. No book of the library has ruby: the test is the chapter "ruby" of `css21.epub`, and `tests/fuzz`. |
| Letters with separate marks (2026-12-24) | A file can store "ế" as "e" and two marks (Unicode NFD), and a Korean syllable as its parts. `joinMark` joins them when the text arrives (`text/Compose.h`, table from `tools/gen_compose.py`), also marks in another sequence. A bit list (`joined_`) counts the further source characters, and a place step above 250 writes them into the page. A letter without a joined form (x̄) gets its marks centered by the renderer (`LetterBox`). A Vietnamese book gave the same picture on all 10,133 pages with 754,000 marks apart. Tests: `tests/marks/run.sh`, and `tests/marks/strange.py` (random books in three spellings that must give the same pages, and nonsense). |
| Indic scripts (2026-12-24, ADR 0006) | `shapeIndic` in the layout, `CpFamily::shape` with `engine/shaper` (CrossPoint's `lib/OtShaper` with `changes.patch`; `test.sh` compares them). A shaped word is one unit (`kShapedBase` + number). A run with `letterSpacingQ == kShapedRun` holds glyphs, not UTF-8, and the text of the book behind them: each code that reads `run.text` must look at it first. Fonts: `scripts/build-indic-fonts.sh` (45 MB with the four scripts below, not in git). Devanagari and Malayalam are tested on the X4. |
| Text from right to left (2026-12-24, ADR 0008) | `text/Bidi.h`: the complete rules of Unicode (UAX #9), tables from `tools/gen_bidi.py`. `resolveDirection` in the layout fills `levels_`; a paragraph without such text stops after a quick look. `placeBidi` puts a line with levels in order, the others take the old way. `PageTextRun::rtl`: the text is in reading order, the pen starts at the right end and draws brackets mirrored; each code that walks a run must look at it. Direction: `dir`, `direction`, `<bdi>`, `<bdo>`, invisible signs (`dirMarks_`), else the letters of the paragraph and the language of the book. Lists, quotations, indents, drop caps and tables are mirrored. Words with vowel points go through the shaper (`engine/shaper/OtRtl.cpp`). Font for the card: `scripts/build-indic-fonts.sh hebrew` (3.8 MB). Tests: `tests/bidi/` (`get.sh` downloads the test files of Unicode once). Real books for tests: `out/hebrew/` (Project Ben-Yehuda, not in git). |
| Arabic, Persian, Urdu (2026-12-25, ADR 0009) | Every word goes through the shaper (`OtRtl.cpp`: joining, marks). Decided by Human: Noto Naskh, wider spaces for even lines, no drop caps. Nastaliq for Urdu is a second family. `joinsWith`: a word joins over the border of an element, not over an isolate (`isolateAt`). `startsNumber`: digits of Persian and Urdu, and verse signs with their number, are words from left to right. The letters of the Nastaliq file have no picture as plain characters: text that is not shaped is invisible there. Words have at most 50 letters in one piece, and a word higher than 2.5 em goes letter by letter. Real books for tests: `out/arabic/` (Wikisource, not in git). |
| Thai, Lao, Khmer, Myanmar (2026-12-24, ADR 0007) | Opt-in: a font family for each script, with its word list (`khmer.words`) in the same folder: `scripts/build-indic-fonts.sh khmer`. The normal fonts do not have these letters (Human's decision). `findWords` puts the line ends of `text/Words.h` into `breaks_`; then the words are shaped as Indic ones, with the syllables beside them as context. Justified lines spread the space between the syllables (`nextSpread`). Rules of the scripts: `engine/shaper/OtSea.cpp`, tables from `tools/shaper/gen_sea.py`. The firmware links `engine/shaper` in place of `lib/OtShaper` (`lib_ignore`); `changes.patch` has the difference. On the X4 since 2026-12-24 (table below). |
| Damaged chapters | `EntityFilter`, before the parser, repairs what browsers accept: `<img>` without an end, end tags that are missing or too many, a bare `<`, a file that ends too early. |
| Text | Anti-aliasing is a reader option, **off by default** (`Options.antialias`; host `--aa`; on the X4 in Text Settings). Off: black and white, ink at ≥ 50 % coverage (`FrameFormat::X4Sharp`). On: aa4, 4 gray levels. Size in pt (default 14). Glyph positions in 1/16 px. Hyphenation off by default. |
| Fonts | `.cpfont` read on demand through small caches. Real small caps, old-style and fraction figures, ff/ffi/ffl ligatures (U+EB00 blocks and U+FB00–FB04, `fonts/src/core/source.ts`). Families: `XO-Bitter`, `XO-Bitter-CJK`, `XO-NotoSans` (Noto Sans with small caps and old-style figures). Equal images are stored once. A family has the files for its reading sizes: for 14 pt text 10, 12, 14, 16, 20 and 38 pt (ADR 0005). |

### Product POC: CrossPoint with the XOReader engine

Build: `~/.platformio/penv/bin/pio run -e xoreader` in the repository folder. PlatformIO links the engine from `xoreader/`. `src/activities/reader/XoReaderBook.{h,cpp}` opens the book with the engine; `EpubReaderActivity::renderBookXo` lays out and draws pages. On the X4 it reads the feature book: page turns, chapter changes, CrossPoint's status bar and menu. Endnotes and word lookup work in a panel over the page (below).

**Memory design (lean mode, `Options::leanMemory`).** What each phase holds:

| Memory | While a page shows | During a layout |
|---|---|---|
| Work block, 24 KB | page data (up to 6 KB; more gets a 12 KB block of its own while the page is drawn) + glyph store (14 KB of records and packed images, kept from page to page) | page index 8 KB + XML parser |
| CrossPoint's 48,000 B frame buffer, lent | - (it shows the page) | layout engine 15.3 KB + its buffers 25.9 KB, and up to 6 KB for tables, images, `:has()` and `<style>` of the chapter; also book open, unzip and image decode |
| Book data (`BookIndex`: hashes of the chapters, the CSS files and each 64th file; the lists are in `zip.bin` and `book.bin` in the cache folder), 0.5-4 KB, and stylesheet, up to 42 KB (a cap; most books less than 12 KB; equal parts of selectors are stored once, `CssStylesheet::refs`) | - | yes, sized to the book |
| Font tables: caches of kerning (6 KB, and 4 KB of rows), records (3 KB) and classes (2 KB); advances for at most 12 sizes and styles and the kerning classes of each style, in pages of 64 letters that exist when the text uses them: 19-28 KB | - (the page file holds the kerning, the glyph store the records) | yes (`CpFamily::beginLayout`/`endLayout`) |

| Measured on the X4 (2026-12-22, Book V, 467-page endnote chapter, empty cache) | Before the night | Now |
|---|---|---|
| Layout | 82.5 s | **20.8 s** |
| Font reads | 15,667 (8.5 s) | **1,059** (1.5 s) |
| Cache writes | 105,913 (5.8 s) | 628 (1.1 s) |
| Free memory at the end of that layout | 11.6 KB (the minimum) | 62.9 KB |

| Free memory on the X4 while... | Bytes |
|---|---|
| a page shows | 114,000 |
| a link is selected | 108,800 |
| a note panel shows | 103,400 |
| words are selected | 108,800 (Book N) |
| a definition panel shows | 105,100 |
| a chapter layout runs (lowest moment, short) | 34,200 to 43,400 (290-page note chapter: 34,160) |
| a note is laid out (lowest moment, short) | 40,300 |
| chapters are prepared, images decoded too (lowest moment, short) | 50,500 (Book N and Book V; 24,000-34,400 before the PNG decoder got its place in the lent block) |

Page draw: median about 60 ms, 30-55 ms for text pages with warm glyphs. An image page takes 2.5 s the first time.

Host checks: `scripts/check-crosspoint.sh BOOK.epub...` renders a book in the normal and in the CrossPoint set-up (`xo-render --crosspoint`) and compares every page and the 1-bit frame; `test.sh` runs it on 11 books. `XO_LENT=48000` uses the X4's lent size (for unzip and image decode; layout needs more on a 64-bit host). `scripts/profile-layout.sh BOOK.epub` profiles a layout.

**Endnotes and dictionary (the panel).** `sim/core/panel.cpp` in the engine, `XoPanelActivity` in the firmware.

| Topic | How it works |
|---|---|
| Presses and fonts (2026-12-30) | A press during the refresh of a move waits (pitfall 110). A script without a ready font: "Loading", then the same note again (pitfall 111). Back ends this wait until the next book opens. |
| A note | Laid out alone, from its own bytes in the note file. No chapter layout, and no "indexing" for each note. The first note of a file makes an index of all ids (`n_<hash>.bin`: about 1.2 s for a 330 KB file). Later notes take about 0.3-0.5 s plus the refresh. |
| What is a note | `openNote` finds the element with the id (for an inline anchor, the `li`, `aside`, `dd`, `td` or paragraph around it). A heading, a book part, or an anchor in running text (a back link's target) is no note: the reader jumps there. Back returns. |
| Panel | At the bottom, or at the top when the link or word is in the bottom half. The link or word stays marked and visible. Whole lines are hidden under the edge, none is cut. Long notes have pages (Previous and Next). Its edge says "page 1/2, 3 of 5" (`drawPanel`, `count`). |
| Buttons | "Left" and "Right" for words. For notes, and on a page that goes mostly from right to left (`openPageGoesLeft`): "Previous" and "Next", because the next word is on the left. The buttons do the same (Human, 2026-12-25). |
| Words | `openPageWords` gives each word's box and plain text. CrossPoint's `Dictionary` (StarDict) looks the word up; `cleanMarkup` makes the definition well-formed. A word cut at a line end is joined. |
| Dictionary files | `/dictionaries/<name>/` on the SD card, selected in Settings -> Reader. The user's card has none yet. `scripts/x4-test-dictionary.py` sends a small test one (`/dictionaries/xo-test`). |
| Host test | `xo-panel --notes / --anchors / --show / --text` (`sim/headless/xo_panel.cpp`), run by `test.sh`. |

**What the reader does with places in the text (2026-12-22).**

| Topic | How it works |
|---|---|
| CrossPoint's `Section` | Has no data with the engine: its file name ends in `.none`, so that no old CrossPoint file is read. Code for the engine asks `XoReaderBook` (`drawnTextAt`, `drawnTextHas`, `pageText`). |
| KOReader sync | `getCurrentPosition()` gives the place of the first character on the page, and CrossPoint makes the XPath from it (checked on the X4: the exact first letter). A place from the server opens through `progress.bin` or `pendingOffsetJump`. **Not tested with a real server: Human does the first sync.** |
| Bookmarks | Found by their place, so they stay correct after a change of the text settings or the orientation. |
| Clippings | `XoPanelActivity`, Clip: "Start" on the first word, "Save" on the last one, also on other pages of the chapter (4 KB of text at most). `XoReaderBook::setHighlights` marks them on the page. The word numbers in CrossPoint's store are 0: only the places count. |
| Chapter title | `updateTocXo`: with more than one table of contents entry in a chapter file, the title is the one of the page. |
| Messages | "Bookmark Added", "Clipping Saved" and the others show again: `renderBook` goes on after `renderBookXo`. |
| Orientation | All four. `XoReaderBook::frame` turns the page as CrossPoint turns its screens; the page size is part of `Layout`. Only portrait shows button hints over a page (`XoPanelActivity::hintsFit`). A change of the orientation makes new page files. |
| Text files | `xoBookFile` (`XoTextBook.cpp`) makes a small EPUB from a TXT or Markdown file, in the cache folder of the book. |
| Images setting | Display, Placeholder (the description in brackets), Suppress, and black and white dots (`FrameTarget::dotImages`, no second refresh). |

**Fonts and Text Settings (2026-12-22).**

| Topic | How it works |
|---|---|
| Font families | The engine reads any `.cpfont` family in `/fonts/<family>` or `/.fonts/<family>` (CrossPoint's registry, `SdCardFontSystem::selectReaderFamily`). Also the families of CrossPoint's Manage Fonts: capitals in place of small caps, headings in the nearest size. Without a selection, or when the family is not on the card: Noto Sans of the firmware. |
| Sizes | A text size takes the nearest file that is at most 10 % too large (`CpFamily::pick`; test: `tests/fonts-engine/sizes.cpp`). The flag `0x0008` in a file's header says "support size" (notes, headings, drop caps): the X4 does not offer it as a text size (`readerFontPointSizes`). The font builder (`fonts/`) sets it. |
| Drop caps | The book says only that there is one. An opening quote before the letter belongs to it. The letter fills two lines: `FineMetrics::dropCapSize` finds the file whose capitals are nearest to line height + capitals of the text. Without a file that large, the largest letter stands on the first line (Human's decision, 2026-12-23). High marks (Ế) move the first line down, and a tail or dot that reaches the third line (Q, Ậ) gives that line the indent too (`FineMetrics::glyphExtent`, `dropCapBeside`). A space after a letter that is a word ("A lamp") is not in the line. |
| Noto Sans | The default: a variable TTF in the firmware (`xoreader/fonts/builtin/`, made by `xoreader/scripts/build-builtin-font.sh`, 2026-12-30), folder name `flash:` (`xoTtf::kBuiltIn`). Every size from 8 to 22 pt, every weight from 300 to 900, small capitals, real drop caps. Its index takes 3.2 s once, a new letter 1.3 ms (from the card: 5 ms). It is also the last font for all other letters. CrossPoint's 16 picture files of Noto Sans are not in the firmware: the few screens that used them (details of a book, sliders) use the menu font. |
| Menus and titles in other scripts (2026-12-30) | `src/activities/reader/XoUiFont.cpp`: the backup of the menu font (`GfxRenderer::setFallbackFont`) is a `CpFamily` of its own with the fonts of the books: Noto Sans of the firmware, then the font of each script, in 8, 10 and 12 pt. All scripts work, also the ones with shaping (`shapeHandler`). Nothing is loaded before the first letter that the menu font lacks. Its drawn letters have files of their own (`u8.bin`...), because a book and a menu must not write to the same file. `XoReaderBook::get` frees it before a book opens, Wi-Fi too (`setReleaseCallback`). A font without an index: the main loop makes it (`xoUi::work`) while no book is open. In the Library with five scripts, 78 KB are free after the page. |
| Settings | `EpubReaderActivity::layoutXo` turns `SETTINGS` into `XoReaderBook::Layout`; the engine takes them as `xo::Options`. Alignment and line height are a user stylesheet, the others are in `LayoutParams` (`setTextOptions`). New ones: `dropCaps`, `smallCaps`, `oldstyleFigures`, `ligatures` (all on), `smoothText` (off). CrossPoint's other fields keep their meaning; line spacing 7 and indent 6 are "Book's Style". |
| Tracking (2026-12-24) | Layout, Character Spacing: -5 to +5 % of the text size, one value for all fonts (`SETTINGS.tracking` 95-105, `LayoutParams::trackingPct`, host `--tracking`). It is added to the `letter-spacing` of the book, in steps of 1/4 px. The space between words keeps its width: a run ends at each space. At -5 %, a novel had 9 % fewer pages and half as many lines with wide gaps. CrossPoint's old setting (-2 to +2 px) is not used. |
| Indent and extra spacing | For a `<p>` outside lists and tables. A paragraph for which the book sets indent 0 (after a heading, in verse) keeps it. Extra spacing: at least half a line after each paragraph; a larger margin of the book wins. |
| Screen (2026-12-30, Human's design) | `XoTextSettingsActivity`, tabs Font, Layout, Style. The Font tab: Font, Size, Regular Weight and Bold Weight (only for a font with weights), then the section "Fallback Fonts": a row for each script of the open book, Other Languages. A value on a scale changes in its row: Up and Down are minus and plus, Done keeps it, Cancel takes the old one. A setting with "Book's Style" or "Automatic" (`Values::special`) is no scale: it opens a list with this value first, the sample follows the selection, and Back takes the old value (Human, 2026-12-30). Fonts, languages and "Get More Fonts" are lists behind a row (`View`). The list of fonts has no `.cpfont` family (only the selected one), and no font that is for one script only. The sample is laid out by the engine as a panel over the open book, or over a text file of one line (`/.crosspoint/xo/sample.txt`), so it works on an empty card. On the row of a script it has text in this script. A change takes 0.2 s + the refresh. A new size takes 1.3-1.7 s and a new weight up to 12 s, so there the sample waits 0.7 s for the last press. |
| Position | The reading position is a place in the chapter's text (`progress.bin`, offset), so a change of the settings opens the same text (`Reader::pageForChar`, `buildToChar`). It stays until a page turn (`xoKeptText`). |
| Places in the text | A place counts the characters of the XHTML body as CrossPoint and its KOReader XPaths do: with all white space, without `<style>`, `<script>`, `<title>` and `<rp>` (`Page::charStart`, `firstChar`, `PageTextRun::place`). A run stores where the source has more characters than the page (`PageTextRun`, "steps"). `tests/places.py` compares the place of every word and the page texts with the source: 1.4 million words, 0 wrong. |
| Old page files | When the settings change, the background work deletes the pages of the old ones, after it prepared the next chapters (`Reader::removeOldPages`, about 70 ms for each chapter; `gens.bin` lists the settings that have pages). Every prepared book must be prepared again. |
| Anti-aliasing | Style tab, off by default. The page shows after the normal refresh; the gray edges come 0.24 s later (upload of the planes 0.09, refresh 0.145 s), then 0.08 s to restore the frame (2026-12-24). The planes are drawn while the first refresh runs, from the page that is still open. With less than 78 KB free, one plane is drawn after it (0.03 s more). A press before them skips them. Human saw no difference in the text (2026-12-22), although the gray refresh ran on every page: the hinted, darkened font has only 18 % gray ink pixels (1.7 % of the page); without hinting 32 %. |
| Images | Always in 4 gray levels, with the same second refresh (0.4-0.8 s more on such pages), also when text anti-aliasing is off. In the first frame every gray of an image is black. A panel over a page (note, definition) has only that frame. |

**TTF and OTF fonts (2026-12-29, branch `xoreader-ttf`, ADR 0010). Since 2026-12-30 the X4 reads only these: `XO_CPFONT` is 0 (ADR 0012). Where this file says `.cpfont` for the X4, that is before this day.**

| Topic | How it works |
|---|---|
| A family | A folder in `/fonts` with TTF or OTF files. The names tell the styles: `Bold`, `Italic`, `BoldItalic`; a file with `Fallback` in its name is only for missing letters (not tested on the X4). A missing bold or italic is made from the regular font. A folder with `.cpfont` files too: these win. A font needs no folder: `Bitter-Regular.ttf` and `Bitter-Bold.ttf` directly in `/fonts` are the family Bitter (`engine/ttf/TtfNames.h`, test `tests/ttf/names.cpp`). With Light, Regular and Medium in one folder, the nearest to 400 is the text. |
| To the engine | Each size looks like a `.cpfont` file (`TtfFamily::Size`), so the layout and the page files are the same. `FontFileSource::drawsImages()`: the records have only widths, and `image()` or `prepare()` draw a new letter. |
| Files | `/.crosspoint/xo/ttf/<hash>/`: an index, and one file of letters for each size (`FILE-FORMATS.md`). Raise `kIndexVersion` or `kImagesVersion` in `TtfFamily.cpp` after a change. |
| Index | Made once, before the engine takes its memory (`xoTtf::makeIndexIfNew`): 6-8 s for Latin, 11 s for a variable font, 12-18 s for CJK. Lowest free memory 25 KB. |
| Letters | 3 ms for a new Latin letter, 5 ms in a variable font, 12 ms for WenKai, 30 ms for Noto CJK (CFF). `lettersAhead` draws those of the next 4 pages in the background. |
| OTF | The same as TTF, also with shaping. A new letter takes longer. Not supported: variable OTF (`CFF2`), `.ttc`. Test fonts: `tests/ttf/make-otf.py`. |
| Weights | "Regular Weight" (300-700) and "Bold Weight" (500-900) in Text Settings, for variable fonts. Each font keeps its own (`XoFontWeights`, `/.crosspoint/xo-font-weights.txt`): Bitter starts at 500, all others at 400 (Human). Italic goes with the text, bold italic with bold. Each pair of weights has its own index and letters. |
| Memory while a page shows | 101-105 KB free (XO-Bitter: 105 KB). |
| Scripts with shaping (2026-12-30) | The index has the layout tables as a `CPSH` part (`LayoutFont` in `TtfFamily.cpp`), so `CpFamily::shape` is the same for both formats. The flash store takes up to 512 KB for one font (`FlashBlobCache`, 24 places). Variable fonts: `Face::variation` in the shaper. The word lists (`khmer.words`) are in `/fonts/words` for all fonts of the script (`CpFamily::onWords`, on the computer `XO_WORDS=DIR`); one next to a font goes before it. `tools/words.py all DIR` makes them, with check sums, and `fonts/words/khmer.txt` takes own words. |
| Letters for code (2026-12-30) | `NotoSansMono.ttf` in the firmware is a source of each family (`TtfSource::mono`). Its weight is 50 less than the text, 450 to 650, bold 700. |
| Memory test (2026-12-30) | `tests/memory/run.sh`: the engine with the settings of the X4 and a heap with a limit (`tests/memory/heap.cpp`). It lays out ten and 19 scripts with less and less memory. A failed request that would stop the X4 ends the test. In `test.sh`, group stress. |
| Tests | `tests/ttf/any.sh` (54 families with the memory of the X4 in 10 s, `--all` for all of them) and `tests/ttf/google-names.py`, both with `out/gf-repo`, a clone of google/fonts (4 GB, not in git); `tests/ttf/run.sh` (tables, damaged fonts), `tests/ttf/parity.sh` (the same pages as with `.cpfont`), `tests/ttf/filters.py`, `tests/indic/compare.py` and `strange.py --ttf` with `out/ttf-families` (`tests/ttf/families.sh --get`, once), `../test/xo_flash_blobs/run.sh`. All in `test.sh`. |
| Any font (2026-12-30) | Human: "they can copy over any ttf fonts and it should fit or render". All 2,073 families of Google Fonts with letters get an index with the memory of the X4. The pairs of letters (kerning) are the hard part, so `TtfLayoutTables::kerning` takes less of them in steps (`Effort`): all exact; the values of the normal weight; the letters of most books; English; none. A step ends after 6,000 reads for a style, or when `room` says that the memory is short. The step stays for the next styles. |
| A font that cannot be used | "Cannot load the font NAME", and Text Settings goes back to the font before (`fontFailed`, `mayGoBack_`). Back ends the wait for an index (`xoTtf::stopIndex`, from the main loop). `trying` in the folder of the font counts the starts of the work that never ended: after two, the font is not tried again, so it cannot stop each start of the X4. New files get a new chance. |
| Names of files | `TtfNames.h`: a style word needs a capital or a sign before it ("Kanit" is not italic). A family without a regular font uses its first file for the text. |
| Heights of letters (2026-12-30) | Letters that are equally high in the font end on the same pixel row: small letters, capitals, small capitals, figures, tops and bottoms (Human: "very clean"). The fitter knew only the heights of OS/2, for one weight, and round tops outside its tolerance got a row by chance: "r" of Bitter was a pixel lower than "o", half of the small capitals at 11 and 12 pt a pixel higher. Now each group (`TtfFamily::groupOf`) has lines that are measured from its own letters (`LetterHeight`, `setLetterLines`). Other scripts are in no group: their pictures did not change. Bitter, five weights, 8 to 22 pt: 463 of 7,569 places wrong before, 0 now. 48 popular families: 0.2 %. The body under a dot or a mark counts too, and the arch beside a stem: "i" at 19 pt was a pixel lower than "n" (Human: "all letters in minimum should have the same x height"), so each top of an outline is put on the lines, not only the highest one. A letter with a mark is fitted alone first, then the mark goes on top with a free row under it (`marksOf`): "ì" has the body of "i", "ư" the one of "u". 16 families, 78,660 letters: 5,744 wrong before, Bitter now 0. Left: letters where the horn of "ơ" or "ư" is one shape with the letter (Charis SIL Bold, Alegreya). Tests: `tests/ttf/heights.py`, `inner.py`, `words.py`. |
| Distances of letters (2026-12-30) | A letter stands on a whole pixel. `render/WordPlaces.h` chooses the pixels for all letters of a word together, for the smallest errors of the distances; the space before a word counts too, and no letter is more than 1 px beside its place. The stems of a picture are moved to pixels, so its ink is up to half a pixel beside its place: a record keeps that in the upper bits of `top` (`topOf`, `besideOf` in `CpFont.h`). Pairs that are wrong by more than 0.6 px: 11 to 22 % before, 0.4 to 1.9 % now; spaces between words 15 to 29 % before, 10 to 18 % now. Lines and pages stay the same, 50 ms for a page. Tests: `tests/words/places.cpp`, `tests/ttf/distances.py`. |
| No half or quarter pixels (Human, 2026-12-31) | Chrome and Android put a letter on a quarter of a pixel. Claude built that for smooth text (branch `xoreader-smooth-trial`, not for the product) and Human compared it on the X4. The distances were better, but the same letter was thicker at one place than at another, and that disturbs more: "minimum" looked like m(inim)u(m). With 256 grays nobody sees it, with 4 one does: a moved stem has gray edges. Half pixels with five kinds of gray edges were also worse than whole pixels. **The rule: first equal thickness and equal heights (vertical), then even distances from left to right (Human: less noticeable).** Memory was no problem, drawing took 25 ms (halves) or 60 ms (quarters) more. `tests/ttf/look.py` makes a book of difficult pages for such a comparison. |
| Letters that change by weight (2026-12-30) | 157 font files of Google Fonts exchange letters at some places of their axes, for example "v" and "w" of Literata Italic (GSUB, FeatureVariations). `TtfLayoutTables::exchanged` reads the conditions of the font, for any axis, and the index stores the right glyph. Test: `tests/ttf/exchange.py`, letters and kerning of a font against HarfBuzz. Not done: the same for the scripts of the shaper. |
| Pictures and pages | `kImagesVersion` is for the pictures only. `kWidthsVersion` names the page files: raise it only when widths change, because each book then prepares its pages again. |
| Not done | Fonts inside a book, optical sizes. |

| Index of difficult fonts on the X4 (2026-12-30) | Reads | Time |
|---|---|---|
| Playfair | 11,259 (before: 301,266) | 25.8 s |
| Merriweather, all axes | 10,658 (before: 1,248,223, about 17 minutes) | 17.2 s |
| Roboto Serif | 11,037 | 14.9 s |
| IBM Plex Sans | 8,635 | 14.0 s |
| Inter, Winky Rough, Google Sans Flex | 3,353 to 6,733 | 8-9 s |
| Kanit, Fraunces, Recursive, Jost | 130 to 374 | 0.7-1.5 s |

| Many scripts, measured on the X4 (2026-12-30, 14 pt) | Before | Now |
|---|---|---|
| Ten scripts in one chapter | no pages | complete |
| 19 scripts in one chapter | no pages | complete, layout 2.1 s, lowest free memory 13.9 KB |
| A book with a chapter for each of 19 scripts | the X4 stopped (test build) | page turns 0.2-1.6 s |
| Free memory with 17 extra fonts, just opened | 53 KB (test build) | 86 KB |

| Scripts with TTF fonts, measured on the X4 (2026-12-30, 14 pt) | `.cpfont` | TTF |
|---|---|---|
| Index, once | - | Khmer 0.7 s, Naskh 0.5 s, Nastaliq 3.0 s, Noto Sans of the firmware 3.2 s |
| A new word, Nastaliq | 9.6 ms | 10.0 ms |
| Lowest free memory in a layout, Khmer; Urdu | 60 KB; 41 KB | 57 KB; 41 KB |
| Draw of a page with known letters | 90-118 ms | 44-94 ms |

**Start with many fonts (2026-12-30).** Each start looked into each font folder and opened each font: 3.7 s with 75 families.

| Topic | How it works |
|---|---|
| Families | `SdCardFontRegistry::discoverFast` reads the names in `/fonts` and compares them with `fontlist.bin`. The same names: no look into the folders. |
| Kinds | `covers.bin` is trusted for each family that has an entry. |
| Check | `xoScripts::check`, the last background work after a start: it opens one font after the other (2.4 s for 75) and stops for a press. A replaced font is found here, and a font in a folder that was empty: the next book gets the new list. |
| Memory (2026-12-31) | The list stays in memory while a book is open. A family took 92 bytes, so 75 families cost 4.5 KB more than 26, and Human saw it in the numbers. Now 12 bytes and its name (`XoFontNames.h`: all names in one block, no list of files). Also, the lists for the weight of a variable font go after each drawing (`TtfOutlineChanges::close`). Lowest free memory in the chapter with 19 scripts: 9.1 KB before, 14.0 KB now; the stress book at 22 pt: 25.5 KB, now 40.2 KB. |
| Measured on the X4, 75 families | List 0.06 s (before 1.1 s). From the start of the reader to the drawn page 1.2 s (before 3.7 s). The first start after a change of `/fonts`: as slow as before, once. |
| Test | `test/xo_fontlist/run.sh` (damaged files), in `test.sh`, group card. |

**A font for each script (2026-12-29, ADR 0011).** The reading font comes first, then the font of the kind of a letter (`text/LetterKinds.h`: 16 scripts, Chinese, Japanese, Korean, all others).

| Topic | How it works |
|---|---|
| Setting | Text Settings, Font: a row for each script of the open book, and "Other Languages". "Auto" is the start value, and it takes TTF fonts first. The choice is in `/.crosspoint/xo-script-fonts.txt`. `src/activities/reader/XoScriptFonts.cpp` knows which font on the card has which kinds (`covers.bin`, read once: about 0.3 s for 28 families). |
| On demand | `CpFamily::memberOf` asks the host (`onKind`) at the first letter of a kind, also during a layout. `XoReaderBook::addKind` adds the font: 3.5-4.7 KB, 0.05-0.3 s. An English book loads none. |
| A font without an index | `KindFont::Later`: the layout ends, `wantsFonts()` is true, and the caller closes the book and opens it again. `readyKinds` makes the index first, in the lent frame buffer (`TtfFamily::Memory::block`): 7-16 s, with 96 KB free and 20 KB in one piece. |
| Old pages | The page file has its kinds and a number of their fonts (`kindsPrint`). Only chapters with such letters are laid out again. |
| The last font (2026-12-31) | The kind `kLast`: the Noto Sans of the firmware, when the reading font, the font of the script and the font for other languages do not have a letter. Before, a card with Noto Serif for other languages showed a box for the back arrow of a note. Test: `tests/ttf/last.sh`. |
| One place decides | `CpFamily::memberFor`. Its answer must depend only on the letter and the fonts, not on what was asked before. |
| Many scripts (2026-12-30) | Each of the 20 kinds can have its own font. A font makes only the sizes that a text uses (`CpFamily::ready`), and it closes when no page needs it and less than 80 KB are free (`rest`). A sleeping font takes about 1 KB, an open one 2.3 KB, before 4.3 KB. During a layout with less than 26 KB, all of them close between two pieces of the text (`restBetween`), so one chapter can have all 19 scripts. If the memory is still too small, half of the fonts must be enough (`setMost`), and so on: boxes, but never an empty chapter. The reader then opens the book once again, because the memory has no holes after that. |
| Limits | A font with more than 512 KB of layout tables is not used for the scripts of the shaper. |
| Test | `tests/indic/strange.py --mixed` (in `test.sh`, stress), host: `XO_BACKUP="khmer=DIR:chinese!=DIR"`, X4: `CMD:BACKUP khmer=Family`. |

| Measured on the X4, 14 pt | Free while a page shows | Lowest | Draw of a page |
|---|---|---|---|
| Bitter (TTF), English | 102-104 KB | 53 KB | 40 ms |
| Bitter, WenKai, Khmer and Noto Serif in one chapter | 83-85 KB | 17-21 KB, 31 KB in the background work | 170-250 ms |
| The same before 2026-12-30 | 75-79 KB | 13-16 KB | 1.3-4 s for a page full of Chinese |

CJK pages (all fonts): the letters that do not fit into the store of 14 KB go into heap blocks while the page is open (`CpFamily::more_`). A Chinese page with XO-Bitter-CJK took 400-560 ms before, a Japanese one takes 150-190 ms now.

**Font files in one piece (2026-12-24).** A font file that was copied into the gaps of deleted files is slow to read. `src/activities/reader/XoOnePiece.h` repairs it. After the chapters ahead are ready, the X4 copies each such file of the selected family and compares every byte (10.7 MB in 23 s, 13.7 MB in 30 s; a press stops it, and it goes on later). At the next start the file gets the blocks of the copy, with one write of one sector (0.6 s for two files). So the file is complete at any moment, also without power. The record is `/.crosspoint/xo/piece.bin`. SdFat has the patch `0006` for it. Test: `test/xo_sdfat/one_piece.cpp` (loss of power at random writes, new versions of the font, errors of the card).

**Library (2026-12-24).** `XoLibraryActivity` takes the place of CrossPoint's `LibraryListActivity`.

| Topic | How it works |
|---|---|
| Tabs | Recent, Author, Series, Name. Author and Series: letter, name, books. A name always shows its books first, also one book (Human, 2026-12-24). The books of a series sort by number, and the number is in front of the title. Few names (at most one screen) show without the letters (setting "Letter Groups"). |
| Files | CrossPoint's `library.idx` stays the list of the books. `books.bin` has their details, `lists.bin` the sorted rows. Both can be made again at any time. `xoBuildLibrary` makes what is missing or old. The first opening of the Library after each start looks at the card for new, changed and deleted books (Human, 2026-12-25: `XoLibraryWork::Check`), with a message only for more than 200 books or 3 new ones. "Refresh Library" (Settings, and the hold menu) does the same at any time. |
| Details | `PackageReader` reads the OPF: title, authors with their sort names, language, series. The EPUB 3 series comes first, then `calibre:series`. A collection of the type "set" is no series (Human's decision). |
| Edit Details | Hold menu of a book. `corrections.jsonl` has what the reader changed, as plain text. The book does not change. "Delete Book Cache" keeps it. When the file says something new, the file wins for this field. A moved book keeps its correction. The home screen and the reader show it too (`Corrections::applyTo`). |
| Names | A name without marks and the same name with marks are one person, shown with the marks. Two names with different marks are two people. Đ is a letter of its own. Articles (The, A, An) count only in English books. |
| Progress (2026-12-26) | At the right edge of a book, "100%" when it is finished. `shelf.bin` has it, because `progress.bin` needs the opened book. The reader writes it when a book closes (`xoKeepPlace`). `src/activities/library/XoMarks.cpp` is the only user of `lib/XoLibrary/XoShelf.h`. A finished book stays at 100 % when it opens again at its last page. A mark for prepared books was built and removed on the same day (Human: the background work is fast enough, nobody needs to know). |
| After the last page (2026-12-26) | `xoSuggestBooks`, at most 5 books, in the sequence of Human: the next number of the series (1), the same author and not finished (2), in progress (2), the next files of the folder. `findNextBooks` in `lib/XoLibrary/XoNextBook.h` chooses from `books.bin`. Before the first opening of the Library, only the last two exist. |
| Home screen | "Library" stands above "Browse Files", in all themes (Human, 2026-12-26). |
| Memory | Nothing grows with the number of books: the sort uses 12-byte windows and a block cache (`WindowFile`). |

| Measured on the X4 (24 books) | Time |
|---|---|
| First build: details of 12 books, lists | 0.69 + 0.08 s |
| Progress of 4 books that were read before there were marks, once | 0.41 s |
| Books after the last page, with 25 books in the Library | 0.14 s |
| After a correction | 0.24 + 0.09 s |
| Refresh without a change on the card | 0.33 s |
| First opening after a start, 42 books (2026-12-25): no change; one book more or less | 0.56 s; 1.4 s |
| 4,096 books | Not measured. In the host test: 28,000 card reads for the lists, thus likely about half a minute. |

**Updates (2026-12-25).** "Check for updates" on the X4 looks only at the releases of `knguyen0125/xoreader` (`src/network/XoRelease.h`). Before, it looked at CrossPoint's, and an update would have replaced XOReader. There is no release yet, and the X4 then says "No update available". XOReader has its own version (`xoRelease::kVersion`, now 0.1.0); `CROSSPOINT_VERSION` is only the base. Test: `test/xo_release/run.sh`. Not tested: a real update over Wi-Fi.

To publish a release (only after Human's approval):

1. Raise `kVersion`, for example to `0.2.0`, and commit.
2. Build `env:xoreader`.
3. Publish a GitHub release with the tag `0.2.0`.
4. Add the firmware to it with the name `xoreader-0.2.0-x3-x4.bin`. With another name, no X4 finds it.

After a merge from CrossPoint, make sure that `OtaUpdater.cpp` still has its `#if XO_ENGINE` parts. "Manage Fonts", the plugin catalog and the default sync server are still those of CrossPoint, on purpose.

**Reading without a wait (2026-12-22).** Chapters are laid out before the reader needs them.

| Topic | How it works |
|---|---|
| While a page shows | After 0.7 s without a press, `EpubReaderActivity::prepareXo` (render task) completes the current chapter, then lays out the next, the one before and the second next, with their images. `xo::PreparePlan` (`sim/core/prepare_plan.h`, test: `tests/prepare-plan`) has the rule: a file with at most 3 pages does not count (title, dedication, half title), but 20 pages of short files count as one chapter, because one book has 703 of them in a row. Why: with "the next 4 files", the first real chapter was ready in 82 % of 163 books in the style of Standard Ebooks, but only in 47 % of 476 others. Setting "Prepare Ahead": 1, 2 (default), 4 chapters, the whole book. It uses the lent frame buffer: the panel keeps its picture. Then the page is drawn into the buffer again, without a refresh. |
| First pages of a chapter | The chapter before comes ahead of the next one, for a reader who jumped there and goes back. |
| A large image that is new | The page shows at once with an empty frame (`drawPage`, `early`), and the image is decoded during that refresh: 0.08 s in place of 2.2 s until something shows. The image itself comes at the same time as before. |
| Opening a book | 0.52 s until the page is drawn, before 0.93 to 1.79 s. The check if 13 font files are in one piece took 0.4 s; it is background work now. |
| A press | The main loop sets `xoStop` at the first contact of a button; a blocking `RenderLock` (menu, sleep) also stops the work (`RenderLock::contended()`). The engine asks between pages and at every read of an unzip, scan or decode (`Reader::setInterrupt`, `guardReads_`). |
| Pause | A stopped layout goes on later from the same place: `Reader::pauseBuild` writes the end of a partial page file and keeps it open, and puts the layout's memory (48 KB and 24 KB blocks) into `/.crosspoint/xo/swap.bin`. Its pages can be drawn meanwhile. About 55 KB (book data, font tables) stay in use until the chapter is complete. A note, a panel, an image decode, another chapter or another screen ends the pause (`dropPaused`, `XoReaderBook::freeForOthers`); the pages so far stay. Limit agreed with Human: 0.2 s more for a page turn. Measured: about 0.08 s (table below, `[PREP] pause:` log line). |
| Opening a chapter that is not ready | Up to 1.3 s without a box. After 0.8 s the layout stops as soon as the page to show exists; the rest is laid out while the reader reads. Longer: the "Indexing" box. The total page count is an estimate until the chapter is complete. |
| Prepare Book / Prepare Books | `XoPrepareActivity`, with progress and Cancel. First the text of all chapters, then the images: Cancel during the images leaves every chapter ready. One book: reader menu (the open book), and the hold menu of a book in Library (tab Recent) and Browse Files. Several: Settings -> Reader -> Prepare Books takes the 5 newest books of the Recent list that are not ready, the next press the next 5 (the list keeps 10). A book that is ready costs only its opening (1-3 s). The screen lies over the caller, so less memory is free than from the home screen: 41,240 B at the lowest (3 books, 130 s). |
| Folders | `sim/core/cache_names.h`: pages in a folder for each set of settings, unzipped files in `x0`-`x7`, images in `i0`-`i7`, all with 8.3 names; the other files in the folder of the book (`/.crosspoint/xo/b/<hash>`). An old folder (`/.crosspoint/xo/<hash>`) moves once, when its book opens: 749 files in 28 s, 83 in 3.6 s (`moveOldFolder`). |
| Stylesheet | `css.bin`: the parsed CSS files of the book, for one `kLayoutRevision`. |
| Files | `ready.bin` in the book's cache folder: which chapters are prepared. |
| Host test | `xo-render --crosspoint --interrupt SEED`: random stops; `test.sh` runs it on 11 books. |

| Measured on the X4 (empty cache) | Time |
|---|---|
| Next chapter, prepared | a page turn: draw 50-85 ms + 0.5 s refresh, no box |
| Jump to a chapter that is not ready (47 pages) | first page after 0.86 s of layout, no box |
| Jump to the 467-page note chapter of Book V | first page after 1.4 s of layout, no box (was 21 s behind a box); the rest in 21 s while the page shows |
| Background work stops after a press | 0-62 ms, 129 ms at most |
| Prepare Book, Book N (65 chapters, 11 of them laid out before) | 97 s |
| Prepare Book, Book Q (384 files, 127 chapters, 242 images; 5 chapters laid out before) | text 8.6 min, images 17.8 min; lowest free memory 25,516 B |
| A book with 1,924 files, first open | index in 1.2 s, 477 B in memory; lowest free memory in the first layouts 53 KB (did not open before) |
| A book with 642 chapters, 12 fast page turns after the first open | index in 0.8 s, 2.7 KB in memory; draw 34-119 ms, layouts pause and go on; lowest free memory 50 KB (did not open before) |
| Prepare Books on 2026-12-23 (CSS 2.1, new pages, most images from an earlier run): Book Q, 127 chapters, 5,697 pages | text 4.3 min (36 ms of layout for a page); lowest free memory 39,596 B |
| The same run: a technical book, 57 chapters, 3,590 pages, about 1,000 images | text 6.6 min (87 ms for a page); lowest free memory 20,128 B |
| The same book after the smaller font tables (commit `d1cb6e4d`, empty cache, from the settings; about 10 KB more from the reader menu) | text 7.8 min with the unzip, images 8.3 min; lowest free memory 34,704 B in a layout, 41,964 B with images |
| Images, both books from an empty cache, unzip and decode (2026-12-23, before and after commit `9c3dd23e`) | technical book, 1,691 small images: 636 s, 324 s; a book with 36 large photos: 135 s, 60 s |
| A book in one file of 3.4 MB (test text, 5,182 pages), first open | first page about 8 s (4 s of them unzip); the rest in 190 s in the background (37 ms for a page), a pause costs 72-108 ms; lowest free memory 81 KB |
| Even lines, the layout of a book with 1,409 pages, without and with them | 45.9 s, 47.1 s (2.6 %) |
| Book E, 103 chapters, in the same run | lowest free memory 35,184 B (11.9 KB before the index of a book) |
| Book Q, layout of a chapter with 55 pages, before and after the smaller book data | 35.5 s, 2.1 s |
| Book Q, a note, with 749 files in the cache | 0.31 s + 0.14 s to draw; 1.54 s with all files in one folder (first: not enough memory, the reader jumped to the note file) |
| Book Q, a page with more than 6 KB of data | draw 570 ms, now 107-118 ms; with smooth text the full turn 2.8 s, now 1.1 s |

| Scripts with shaping, on the X4 (2026-12-24, firmware `92970140`, 14 pt) | First page after the opening | Layout for a page | Lowest free memory |
|---|---|---|---|
| Hindi (1 page) | 0.4 s | - | 67,824 B |
| Malayalam (52 pages, few different words) | 0.7 s | 0.03 s | 65,900 B |
| Thai (28 pages) | 1.4 s | 0.19 s (0.32 s before each word was shaped once) | 68,184 B |
| Lao (30 pages) | 1.7 s with the word list into flash | 0.22 s | 67,340 B |
| Khmer (25 pages) | 4.3 s with the word list into flash, 9 s with a jump to page 2 and a search for free space | 0.21 s (0.40 s before) | 67,460 B |
| Myanmar (61 pages) | 2.7 s with the word list into flash | 0.33 s | 65,708 B |
| Hebrew without points (a novel, 2026-12-25) | 0.5 s | 0.06 s | 45,896 B (chapters ahead) |
| Hebrew with all points (a poem, 29 pages) | 1.3 s | 0.15 s | 39,112 B |
| Arabic (Noto Naskh, one chapter of 393 pages, 2026-12-25) | 1.3 s | 0.18 s | 38,080 B |
| Arabic with all vowel marks (the Quran) | - | 0.49 s | 44,456 B |
| Urdu in Nastaliq (chapters of 21 and 171 pages) | 1.6 s, tables into flash | 0.6-0.8 s | 28,904 B |

| Pause, measured on the X4 (2026-12-22, Book V, empty cache, commit `00dcd506`) | Result |
|---|---|
| Cost of a pause | load 29-32 ms + save 46-54 ms: median 78 ms, 83 ms at most (22 pauses) |
| From a press to the end of the background work | 50-60 ms, 88 ms at most |
| Page draw while paused | 53-150 ms |
| 28 fast page turns in the 467-page chapter | 222 pages laid out meanwhile; the count never went back, no box |
| 26 page turns as fast as the refresh allows | the reader reaches the last page made after 5-8 turns; that turn takes about 0.55 s more, no box |
| Free memory | paused 55.7-65.1 KB, after the preparation 113 KB, lowest 37.7 KB (a note layout) |
| Page counts with and without pauses | equal (chapter file 18: 467, chapter file 20: 380) |
| Menu, note, home screen, previous chapter during background work | the pause ends, memory comes back (108 KB free in the menu) |
| Reset during a layout that went on after a pause | the book opens at its page after 1.0 s of layout; the chapter in work starts again, complete chapters stay |
| Page turn back into a chapter that is not ready (16 pages) | needs all pages of the chapter: 1.5 s of layout, so the box shows for a short time |

A restored tag of the state before this work: `v0.1.0-night-100kb` in both repositories; its firmware is `out/x4-backup/xoreader-v0.1.0-night-100kb.bin`.

**Few SD reads.** `scripts/count-reads.sh BOOK.epub...` counts font reads by kind with the X4's cache sizes. Two files in the cache folder keep what earlier work read: `fonts.bin` (kerning, class, record and advance caches, from layout to layout) and `glyphs.bin` (the glyph store, over a layout and a restart). The glyph store drops its least used glyphs when it is nearly full.

| Font reads (host, X4 cache sizes) | Before | Now |
|---|---|---|
| Book V, layout / layout and 40 pages per chapter | 21,845 / 52,024 | 2,818 / 13,878 |
| Book N, the same | 27,000 / 37,215 | 2,326 / 5,736 |

Testing on the X4: start each run with reader menu -> Delete Book Cache (it deletes CrossPoint's and the engine's cache), so results are not from warm caches. The sleep timer is off on the user's X4 (Settings -> Display).

Drive the X4 from the Mac: `scripts/x4-drive.py` flashes, records and sends lines from a command file (`CMD:KEY NEXT|PREV|CONFIRM|BACK|HOME`, `CMD:SCREENSHOT`, `SLEEP s`); screenshots are saved as PNG. `CMD:MV from|to` renames a file on the card. `scripts/x4-put.py FILE /folder/name` sends a file over USB (8 KB in a second; stop the recorder first). `NEXT+6:0.15` in `x4-keys.sh` presses a key 6 times without a question between: for tests of fast presses. Easier: `scripts/x4-session.sh NAME [firmware.bin]` (flash and record to `out/x4-backup/NAME.log`), then `scripts/x4-keys.sh CONFIRM:4 "NEXT*5:0.8" SHOT`. Start each command line with `@SCREEN` (`@Home`, `@EpubReader`, `@EpubReaderMenu`...): see pitfall 36. `scripts/x4-times.py LOG` lists page turns and background work. `HOLD` is a long press of Confirm. `UP`, `DOWN`, `LEFT`, `RIGHT`, `POWER` press this button of the device. More test commands: `CMD:FONT family|pt|weight` (not saved), `CMD:BOOK path`, `CMD:SCREEN`, `CMD:LS path`, `CMD:DICT folder`. On CrossPoint's home screen, BACK is "Resume"; in the reader, CONFIRM opens the menu.

### Device state now

On 2026-12-30, the first X4 got `out/x4-backup/xoreader-memory-1.bin` (fast start, clean letters, small font list). The second X4 got the same build on 2026-12-31 (61 font families). Before it: `xoreader-ux-3.bin` (Text Settings with "Fallback Fonts" and lists, the reader menu with tiles). Before it: `xoreader-scripts-7.bin` (all scripts in one book, the menu entry for links). Before it: `xoreader-notes-2.bin` (presses in the word selection, fonts in notes). The font of the second X4 is Bitter (TTF), selected by Human.

On 2026-12-30, the first X4 got `out/x4-backup/xoreader-any-font-4.bin` (any TTF font). Its card has 49 font families more, from Google Fonts in their original form and some others, and two damaged ones for tests in `/Test Books/Fonts`. The build before it was `xoreader-vertical-3.bin`; its notes follow.

On 2026-12-30, the first X4 got `out/x4-backup/xoreader-vertical-3.bin` (forms of each region, vertical lines). Its card has ten small test books more, `/Test Books/Scripts/CJK-*.epub`. The build before it was `xoreader-ttf-only-2.bin`; its notes follow.

On 2026-12-30, the first X4 got `out/x4-backup/xoreader-ttf-only-2.bin` (branch `xoreader-ttf`, commit `92847c02`: no `.cpfont`). The build before it was `xoreader-backup-16.bin` (`be820ae1`), which still reads `.cpfont`. All `.cpfont` families are deleted from its card (154 files, copies in `xoreader/out/x4-fonts` and `xoreader/out/indic-fonts` on Human's Mac). `/fonts` has 27 folders: 26 TTF families, and `words` with the four word lists. The families for the scripts are the files of `scripts/build-font-release.py`. **The second X4 has only `.cpfont` fonts:** with this firmware it shows Noto Sans until it gets TTF files.

Check of this build: 17 scripts, 28 different pages. Each screenshot of the X4 had the same pixels as the page of the Mac (`xo-render --aa --crosspoint --margins 14,8,27,8 --no-hyphenate`, gray levels above 200 are white). Lowest free memory in this run: 23 KB, in the background layout of a Hebrew chapter with vowel points.

On 2026-12-29, the first X4 got the trial of TTF fonts (`out/x4-backup/xoreader-backup-15.bin`, branch `xoreader-ttf`; the build before it was `xoreader-ready-dot.bin`). Its card has `/Test Books` (74 books), 19 font families for other scripts, and seven TTF families in `/fonts` (Bitter, Bitter Variable, NotoSans, NotoSerif, LXGWWenKai, NotoSansCJK, NotoSerifCJK). Before that: The X4 (serial number `9C:CC:01:63:E1:30`) runs a test build of the Library with progress, still with a dot for prepared books that is not in the code any more (2026-12-26; copy: `out/x4-backup/xoreader-ready-dot.bin`; its version line says `cd7abd56`, because it was built before the commit). (The ones before: `xoreader-box-ends.bin` (`7eae5530`, still on the second X4), `xoreader-own-updates.bin` (`ac9ddc62`), `xoreader-pictures-formulas.bin` (`889426c0`), `xoreader-library-check.bin` (`d9c96fb8`), `xoreader-arabic.bin` (`e91a7a34`), `xoreader-hebrew-2.bin` (`5d840ad3`), `xoreader-hebrew.bin` (`f3b1a704`), `xoreader-page-faults.bin` (`269cf354`), `xoreader-library-6.bin` (`e750b3d7`), `xoreader-one-piece.bin` (`7e4df7c3`), `xoreader-free-space.bin` (`1be82417`), `xoreader-shape-once.bin` (`92970140`), `xoreader-fat32.bin` (`432ea36e`), `xoreader-scripts.bin` (`aae9f41b`), `xoreader-marks.bin` (`424ea1a6`), `xoreader-hyphens-ruby.bin` (`3511276f`), `xoreader-stress.bin` (`1b851482`), `xoreader-page-check.bin` (`3480fe19`), `xoreader-dropcaps.bin` (`2ee32eaa`), `xoreader-css21.bin` (`9c3dd23e`), `xoreader-cache-folders.bin`, `xoreader-book-index.bin`, `xoreader-many-files.bin`, `xoreader-clippings-landscape.bin`, `xoreader-text-settings.bin`). It reads its fonts from `/fonts/XO-Bitter-CJK`. **The card was cleaned on 2026-12-26 (Human):** `/fonts` has only `XO-Bitter-CJK` and `XO-Bitter`; the other families, the fonts for other scripts, `/Test Books`, `/xo` and the old fonts are gone. For a test, copy them again: all families are in `xoreader/out/x4-fonts` and `xoreader/out/indic-fonts` on Human's Mac, books go over USB with `scripts/x4-put.py`. Delete them after the test. macOS writes `._` files next to each copied file: delete these too. **Human has a second X4** (serial number `70:AF:09:5E:52:00`; the first one has `9C:CC:01:63:E1:30`). It got `xoreader-box-ends.bin` on 2026-12-26, in place of CrossPoint 2.1.0 (the same bytes as `crosspoint-2.1.0-x3-x4.bin`; partition table, NVS and otadata are in `out/x4-backup/x4-second/`). Its card has 32 books and the old fonts `ND_Bitter_M` and `ND_Bitter_M_CJK` in `/.fonts` (no small capitals, 8 to 18 pt). Not tested: a book with a reading place from CrossPoint. The name of the port changes: compare the serial number before an installation. **Every firmware before `432ea36e` can cut or misread files on a card with reserved FAT32 bits (pitfall 74): do not go back to one of them with this card.** Older firmware needs them in `/xo/fonts` with their old names (`ND_Bitter_M_SC_CJK_14.cpfont`...): move them back first (`CMD:MV`). Older versions: `out/x4-backup/xoreader-pause.bin` (commit `00dcd506`), `xoreader-prepare-ahead.bin` (`7edb8677`), `xoreader-v0.1.0-night-100kb.bin`; CrossPoint 2.1.0: `crosspoint-2.1.0-x3-x4.bin`.

**Flash: 98.0 % in use (6,422,531 B, 2026-12-31, with Noto Sans in the menus in four sizes; the title size takes 51 KB), 98.3 % before (6,445,109 of 6,553,600 B, 2026-12-30, with the fast start and clean letters), 98.0 % before (6,421,183 B, with any TTF font), 97.9 % before (6,417,621 B, with vertical lines), 97.6 % before that (6,399,465 B, without `.cpfont`), 98.5 % before that (6,453,207 B), 97.4 % before the TTF fonts (6,384,509 B, 2026-12-26; Hebrew took 24 KB, Arabic 7 KB, pictures and formulas 22 KB, the progress in the Library and the next book 15 KB).** What could go out, with the size from the map file. Nothing goes without Human's decision:

| Part | Size | Who loses something |
|---|---|---|
| Menus in 35 languages | 475 KB | Readers of these languages. English and Vietnamese need about 30 KB. |
| Bluetooth (page turners) | 335 KB | Owners of a remote control |
| Hyphens: German 197, Norwegian 151, Dutch 59 KB | 407 KB | Readers of books in these languages, when hyphens are on. They could move to the card. |
| File transfer and its web pages | 160 KB | Everybody who copies books without a cable |
| CrossPoint's own EPUB layout | 97 KB | Only definitions with HTML and the details of a book use it. XOReader's panel could take over. |
| Catalogs (OPDS) | 69 KB | Users of a book server |
| Plugins | 63 KB | Users of plugins |
| Weights of Noto Sans under 400 | 130 KB | Thin text without a font on the card |

**Vertical lines (2026-12-30, ADR 0013).** The layout works on a page that lies on its side (`turnPage`, `sheet_`), the renderer turns it and lets single characters stand (`PageRenderer::turned`).

| Topic | How it works |
|---|---|
| Who stands | `text/Vertical.h`: `vertical::number(cp, page.vertical)` puts `kFormUpright` on the number. **Each code that measures or walks along a run must use it.** `FineMetrics::stands` answers for brackets and quotes: only with a form of the font. |
| The page itself | Images, borders and links are stored in its places (`standUp`). `PageWord::height` is more than 0 for a word in a vertical line. |
| Setting | Text Settings, Style, "Vertical Text": Automatic, On, Off. The row shows only for a book with Chinese or Japanese text. |
| Host | `--vertical N` (0 as the book asks, 1 always, 2 never) for `xo-render`, `xo-panel`, `xo-check`. `tests/cjk/turn.py` makes a Japanese book of any book, for tests. |
| Tests | `tests/cjk/run.sh` (in `test.sh`): 203 pages, 9,522 words. Every fourth book of `tests/fuzz` is vertical. By hand on 2026-12-30: four novels as vertical books, 378,000 words, 0 wrong; the marks compared with Chrome. |
| X4 | Pages equal to the Mac. A page with known letters: 40-430 ms (280 characters). Lowest free memory 60 KB. |

**Forms for each region (2026-12-30).** Noto CJK has other forms of about 11,800 Chinese characters for Japan and 8,000 for the mainland (GSUB `locl`). Before, all books had the forms of Taiwan, and 。」 touched each other.

| Topic | How it works |
|---|---|
| Which region | `letterKinds::regionOf`: the language of the book ("zh" alone is the mainland). A Japanese run has `kStyleJapanese`, as before. |
| The letter | Bits 21-23 of a letter's number in `CpFamily` say which form it wants (`kFormBook`, `kFormJapanese`, `kFormUpright`). `CpFamily::indexOf` asks the font only for a letter that is new on the page. |
| The font | `Forms` in `TtfFamily.cpp` makes the tables, `TtfFamily::form` reads them. `kIndexVersion` 11. |
| Space of 。、」 | `compression` in the layout: a pair gives half an em, but not beside a stop in the middle of its space. The index knows that for each region (`stopInMiddle`, measured from the outline). |
| Width | All forms of a Chinese character are equally wide. Quotes and dashes are not: these are measured with their form. |
| Tests | `tests/ttf/forms.py` compares each character with HarfBuzz, 302,420 cases (`tests/ttf/run.sh`). `tests/cjk/make.py` makes the test books. X4: 6 pages equal to the Mac. |
| X4 | Index of Noto Serif CJK 24-34 s once. A page with known letters 83-180 ms. |

### The new user interface (in work since 2026-12-31, branch `xoreader-ui`)

Human approved the design (a clickable model, link in `xoreader/NOTES.local.md`; rules in `xoreader/decisions/0014-one-user-interface.md`). The X4 comes first.

| Part | State |
|---|---|
| "UI Theme" and the themes Classic, Lyra Extended, RoundedRaff, Cover Grid | Removed. Lyra is the only look (`UITheme::theme`). A merge from CrossPoint shows their files as deleted: keep them deleted. |
| Select on the page (`XoPanelActivity`, rules in `XoSelect.h`, test `test/xo_select/run.sh`) | Done for the buttons. Hold Confirm on a page ("Hold actions", "Hold time" in Controls). A strip shows Words, Notes, Clip, and another hold goes to the next one. The book keeps Words or Notes and the last note (`select.bin`), so the notes go on after it. In an open note, Previous and Next go through its pages, then to the next note. Confirm goes on, then closes. No jump into the note file any more. |
| Bookmark on the page (`drawFoldXo`, `BaseTheme::drawStatusBar`) | Done. Two small signs (Human, 2026-12-31): a ribbon beside the page number, and a folded corner at the top right, 15 px with a margin of 5, at most 24. The fold starts at the corner that one can see: the frame of the X4 hides 9 px at the top and 3 px at the sides, and the corner of the glass has a radius of about 9 px. Without a status bar only the fold shows. No popup. The page shows it at once, the saving comes after it (`bookmarkTick`). |
| Reader menu | Done for the buttons. `XoReaderMenu` draws it over the lower part of the page: 1 Close, 2 Bookmark, 3 Contents (Human, 2026-12-31), 4 Options. Above its line stands the chapter ("Page 5 of 7"), below it the book ("27% of the book", the time left). The side buttons do nothing while it is open. In Contents the open chapter stands in the middle. The line has a mark for each chapter, at least 4 px apart, from the first 200 entries of the contents (91 entries: 190 ms, once for each opening of a book). `XoContentsActivity` (Chapters, Bookmarks, Clippings) and `XoOptionsActivity` are lists over the page. No line of the page is cut (`XoReaderBook::showLinesBetween`). The styles List and Tiles and five old screens are deleted. Not in the menu any more: screenshot, QR code, "Delete Book Cache". |
| Home (`XoHomeActivity`, `XoStatsActivity`) | First version on the X4 (2026-12-31). The book with its chapter, 1 Library, 2 Resume. The selected book has the gray background of the rows (Human: a ring was ugly). Reading time without a clock: `lib/XoLibrary/XoStats.h` (`stats.bin`, test in `test/xo_library`). Not tested yet: real reading times, "time left", a cover that must be made, no book, landscape. |
| Library | Done for the buttons. "Files" is the fifth tab: `FileBrowserActivity` with the same tabs, so only one of the two screens is in memory. Up from the first book: the tabs, Up from there: the last book. Select on a tab: the next tab, a hold: search. A hold on a book: its options, now also "Mark as finished", "Reverse the sequence" and "Delete Book Cache" (the place in the book stays, `xoClearCacheKeepPlace`). |
| Reading time from CrossInk (`lib/XoLibrary/XoCrossInk.h`) | Taken over once from the card, by reading only: the sums at the first look, each book when it shows or is read. Tested with made files of all versions, and with the card of Human (2 h 33 min). Reading places and bookmarks of CrossInk are not taken over: its cache folders have other names (`epub_` and FNV-1a with 64 bits). |
| Settings | Done for the X4: Reader, Library, Connectivity, System, and in System also Display and Controls. `kRows` in `SettingsActivity.cpp` has each row with its section, heading and sequence. A setting that is not in the table comes at the end of its section, so nothing gets lost. English labels have sentence case now. Open: "UI font" and "UI size" of the design (the menu has one font and one size), the screens File transfer, Progress sync and OPDS. |
| Look of the menus (2026-12-31, Human: "all follow designs") | Font: Noto Sans 500 and 700 (`xoreader/scripts/build-ui-font.sh`); with 400 the small letters break at one bit for each pixel. **Four sizes, in pixels and even (Human): 28 bold for titles (`UI_TITLE_FONT_ID`), 24 for rows and values (`UI_12`), 20 for second lines, tabs and headings (`UI_10`), 16 for the status line and buttons (`SMALL`).** The line box of the font is 1.25 em with the capitals in its middle, else the text hangs low in a row. Lists: `UiListActivity::syncListViewport` sets the look for all of them: bold values, rows of 48 px (72 in the Library, with an author or without), only complete rows, one right edge for values, boxes and "›" (`icons/checkbox.h`). When a value does not fit beside its name, all values of the list are smaller. "›": the row opens a screen or a list of choices. A setting with two states has the box, never "On" and "Off". Tabs: `XoTabBar.cpp`. No line below a title, no "«" on the buttons, sentence case. |
| After a review by the rules of Emil Kowalski (2026-12-31) | A white edge around the letters on the gray of a selection was tried and removed: Human saw it on the X4, "horrible". The gray stays as it is. Choices and the actions for a book are normal lists: call `OptionPopup::asList(marks, apart)` after `show()` (`XoOptionList.cpp`); a question before a deletion stays a dialog. Hold on a book: only what changes this book, "Delete…" last and apart. Hold on a tab: Search, Reverse the sequence, Refresh library. The button says "Remove" when the page has a bookmark. |
| Other languages | 14 words of the reader menu and the Library have a translation in all languages (made by Claude, not checked by a native speaker). About 165 newer texts exist only in English and Vietnamese. All of them in 33 languages would take about 70 KB of flash (estimate). |
| Touch, X4 Classic, X4 Pro | Open. `env:xoreader` is for the X4 only. |

### To-do (in priority order)

**The next two challenges (Human, 2026-12-30). Each needs a plan and an approval before the work starts:**

- **Deferred by Human (2026-12-30): not needed now.** Fonts inside the book (`@font-face`, 23 of 650 books on 2026-12-30: one of them has a rule for `body` or `p`, a rule for a class was not examined; files up to 2.3 MB, at most 14 in a book, one book with scrambled fonts, no WOFF). The parts exist: `engine/ttf/` draws them, and `CpFamily` takes more than one font.
- (Done: vertical Chinese and Japanese, 2026-12-30.) Test it with real books: the library of Human has none.
- (Decided by Human, 2026-12-30: no repair.) Noto Sans, Noto Serif and Bitter Italic have no designed small capitals for 46, 46 and 32 of 73 Vietnamese letters, and none for Cyrillic. These letters stay reduced capitals with thinner lines: small capitals must come from the font.

**The next firmware collects layout changes** (work of 2026-12-23, agreed with Human). Done: nine CSS rules, chapters ahead by a better rule, defaults that follow the book, the dictionary for drop caps, hyphenation in 14 languages, ruby, small capitals in Noto Sans, a faster gray step. Installed on 2026-12-24. The next installation needs its own approval.

Found by the page check (643 EPUB files; pages with the fault at 10 / 14 / 20 pt, 2026-12-26; in brackets the morning of 2026-12-24):

- **"Get More Fonts" has no download yet (Human, 2026-12-30: later):** it reads `manifest.json` of a pre-release on GitHub, for example `fonts-1`, and gets a font with its word list. `scripts/build-font-release.py` makes the content. The upload needs Human's approval. Until then the screen says how to copy files.
- **List numbers beside a paragraph from right to left are cut at the edge** when the list itself goes from left to right (`tests/cjk/notes.py`, items 10 and 11). Seen on 2026-12-30, on the Mac and on the X4.
- **Spaces between words are up to 0.5 px wrong:** a page stores the start of a word (`PageTextRun::x`) as a whole pixel. A fraction there needs a new page format.
- **Kerning of more than 8 px is cut** (a page stores it in one byte, 1/16 px): "KT" of Ruthie at 14 pt has 9.6 px. Only decorative fonts, and very large headings.
- **Variable OTF fonts (`CFF2`)** are refused. They are rare: Google Fonts has TTF files.
- **(Done: kerning of the font builder, 2026-12-29.)** 3,599 of 700,000 pairs in XO-Bitter were wrong by at most about 1 px: the exceptions of a lookup were added to the value of the class. Now the first subtable that knows the pair decides, and HarfBuzz gives the same for all pairs. The two reference fonts and 569 reference pages are new. The font files on Human's cards, and the CJK families in `out/`, still have the old kerning: build them again with the next change of the fonts, because new files make each book prepare again.
- **A cover in a PNG file of Project Gutenberg (1600 x 2400) takes 13 s** at the first opening, before 25 s (2026-12-29: no divisions for each pixel in `pngle.c`). The page shows after 0.1 s with an empty frame. The rest is the unzip and the filters of 11.5 MB.
- **Words cut in narrow table columns** (2,814 / 11,563 / 30,496; before 2,917 / 11,785 / 33,491). Human: ignore them for now. KOReader draws tables at 80 % of the text size. On the 60 worst runs this has 11-15 % fewer cut words, but Human decided on 2026-12-24: tables keep the full size.
- **One letter wider than its column** ("over", 5 / 234 / 1,416; before 159 / 651 / 3,753). Only tables with many columns are left. The lines that were 5-8 px too long are repaired (pitfall 78).
- **Lines over each other** ("touch", 74 / 160 / 358; before 98 / 408 / 413).
- **A line ends although the next word fits** ("early", 305 / 996 / 2,246; before 1,145 / 2,946 / 5,685): the rest is not examined.
- Small: text over a border ("onimage", 129 / 190 / 635), one word alone on a line (1 / 19 / 262), a frame some pixels below the page (15 / 63 / 2,273). No blank page is left (before 9 / 33 / 50).

**Speed and memory (measured 2026-12-30, deferred by Human: fast enough for now).** An English page turn takes about 575 ms: draw 30, upload 40, panel 505. Of 252 KB of heap, 102 KB are free while an English page shows. The rest: frame buffer 48, tasks 34 (most of it never used), work block 25, small blocks 18. Ideas, in the sequence of their use:

- Smaller stacks for `esp_timer` (0.3 of 4.6 KB in use), the timer service and the idle task, and `CONFIG_HEAP_POISONING_DISABLED`: about 8-10 KB. The lowest moment with several scripts is 17-21 KB, so this comes first.
- Draw the letters of Chinese pages earlier (up to 4 s for a page with many new ones), and a new TTF size in Text Settings faster (1.3-1.7 s).
- `FREEINK_X4_FAST_DU_SHORTCUT`: about 80 ms less for each refresh. The SDK has it off after reports of ghosting, because it does not load the temperature. Only as a setting, after days of reading. The display bus at 20 MHz: about 20 ms.
- System code from IRAM to flash (`CONFIG_RINGBUF_PLACE_FUNCTIONS_INTO_FLASH` and others): each KB goes to the heap.

New after the night of 2026-12-22:

- **Wrong places of words in very strange combinations** (stress test: list numbers in `<pre>`, one letter for each line with `::before`): the words show, but a bookmark or a clipping there is some characters off.
- **CSS that is left:** counters, embedded fonts (90 of 632 books), `float` of a block without a width (an ordinary block now).
- **Fonts with phonetic letters and signs (2026-12-24, built and tested on the Mac):** all XO families have IPA, modifier letters (ʿ ʾ), technical signs, brackets ⟨ ⟩ ⌈ ⌋, numbers in circles, and `XO-Bitter` the back arrow of notes. The CJK families also have Armenian, Georgian, Ethiopic and Cherokee. The old letters have the same images. On Human's card the new `XO-Bitter` and `XO-Bitter-CJK` wait in `/fonts-new`: new font files make each book prepare again, so move them to `/fonts` (`CMD:MV`) together with the next firmware. The Noto Sans in the firmware has no IPA.
- **Library with thousands of books:** the build time is not measured on the X4, and now each first opening after a start needs a look at the card. If that is too long, it needs a limit. A phone page for the details of books is an idea for later (Human).
- **(Done: free space on the card, 2026-12-24.)** On the X4, a new book directly after a restart: 22 writes in 26 ms; before, 6 writes took 2,986 ms. SdFat looked for a free block from the start of the card's table after each start, and after a deletion near the start of the card: 2-3 s, in old logs too (3.0 of 3.5 s when Human's book opened). Patch `0005` takes the place from the FSInfo sector, saves it after each 2,048 blocks, does not go back after a deletion, and reads 4 KB at a time: 6 reads after a start in the test, before 443. Look for `write N/3000 ms` in the `[IO]` lines.
- **Word list in flash (repaired, not measured on the X4 yet):** the parts are taken from the last to the first, so a missing part does not push out the others.
- **(Done: new fonts on the card, 2026-12-24.)** The 5 XO families and `Libron-XO` in `/fonts` have monospace letters, and the ones with CJK and `Libron-XO` also phonetic letters. Each file was compared after the card was mounted again. Code, underlines and a clipping of two paragraphs were tested on the X4. 6 of the 13 new files of `XO-Bitter-CJK` (8 to 18 pt) lay in many pieces: the X4 had copied 4 of them, the other 2 follow after the next start (4 at a time, the log says "not possible" for the rest).
- **Two of the 632 books have a chapter whose file is missing.** That chapter cannot open.
- **Battery use of the background work** is not measured.
- **Gray step:** the two uploads of the planes take 77 of the 90 ms between the refreshes, because the display bus runs at 10 MHz. The SDK has `FREEINK_X4_OVERCLOCK_SPI` (40 MHz). Its documents name 20 MHz as the write limit of this display controller, so 40 MHz can give wrong pixels. Estimates for the grays after the page: 0.24 s at 10 MHz (measured), 0.20 s at 20 MHz, 0.18 s at 40 MHz. The page itself would show 0.02-0.03 s earlier. Claude recommends 10 MHz: the gain is hard to see.
- **Not tested on the X4 yet:** "Go to %", which now goes to the page and not only to the chapter start.
- (Done, 2026-12-30: "Links and Footnotes" was missing in the menu while a font got its index. The reader remembers the links of the page, `xoPageHasLinks`, and a panel waits for the book, `panelWaitsXo`.)
- **"Book data" before each new chapter:** the stylesheet comes from `css.bin` now. Measure it again.
- **Test Up and Down in the word selection by hand.** The serial test keys have only Next and Previous.
- **EPUB files with copy protection** (CrossPoint's `decryptor`) do not open with the engine: it reads the ZIP itself.
- **Comparison with KOReader.** `xoreader/tests/koreader/run.py BOOK...` draws chapter openings with KOReader's engine and with ours, and lists the largest differences (pictures in `out/koreader/compare`, not for git). 40 random books on 2026-12-24, 3,905 pages: 1,759 the same (before 1,530), 887 with other line breaks only, 1,236 different. Known reasons for a difference, all on purpose: dedications in the middle of the page, images in px grow with the text, large headings get smaller letters, no line under links in headings. Compare more books after a change of the defaults.
- **Formulas: a sign over a word or a number** (a hat over "line", a bar over "0100") stands behind it as a small letter: about 25 formulas in two books. A mark over one letter of a word would be misleading.
- **Nastaliq is slow to lay out** (0.6 to 0.8 s for a page): 9.5 ms for a new word, against 1.8 ms with Noto Naskh. It works in the background, so page turns are normal. A chapter of 171 pages took 104 s. Ideas: filters for the lookups in the font file (CPac), a larger store of shaped words.
- **Notes and the dictionary in Arabic** are tested on the Mac only. The card has only the 14 pt files of the two Arabic fonts.
- **Letters with separate marks are tested on the Mac only.** The X4 has the code since 2026-12-24: open a book of this kind there.
- **Test the first real KOReader sync** (Human).
- (Done: Noto Sans has every size, 2026-12-30.)
- **The families of CrossPoint's Manage Fonts are tested on the Mac only** (Literata, Alegreya, NotoSansSC: 6 sizes from 8 to 18 pt, no small caps).
- **`xoreader-fonts` on GitHub:** a release with the built fonts and a manifest, for Manage Fonts. Human wants it at the end of this work, after a separate approval.
- **Side indents of quotes and lists** (2 em and 1.5 em): Human thinks that they are a little too large on the X4, and put this aside for now.
- **Font builder:** Human agreed on 2026-12-23 to move it to a repository of its own later (`xoreader-fonts`, first only on the Mac). The connections: `SmallCapsBlock.h` and `FigureBlock.h`, the flag `0x0008`, and the engine for the preview (`scripts/build-web.sh`). A public website and a release of fonts are not decided.
- **Font file format:** records and images of common letters next to each other would cut the remaining reads of cold pages.

Older items:


1. **Slow first layout of the imprint chapter (5.2 s for 3 pages, cold).** Other cold chapters take 0.3–3 s. Find out why (likely font tables loaded cold during the first layout after boot).
2. **Cold drawing of non-Latin pages.** The first draw of a chapter IX–X page takes 0.75–1.5 s (glyphs read from the SD card). Prepared turns hide it; a press during preparation or a kept press does not.
3. **Back turns are slower.** Only the next page is prepared. Prepare the previous page too, if memory allows.
4. **A press kept during the gray pass (AA on) turns to a page that is not prepared** (+70–350 ms of drawing).
5. **Cold-boot drawing is slow.** After a restart the glyph cache is empty: the first pages draw in 100–600 ms instead of under 100 ms. The cover decode on a cold title page took 4.2 s.
6. **Layout speed.** Cold chapter layout is 0.3–3 s (an advance table is one idea).
7. (Done: anti-aliasing is in Text Settings.)
8. (Done or dropped with the POC report.)
9. (Done or dropped: ADR 0004 replaces ADR 0001. An own font builder, the `.cpfont` format stays, no shaper on the X4.)
10. **Later:** reading position saved over restarts, a book block for very long books (the 642-chapter book needs 140 KB), refresh-frequency setting (the user chose a full refresh every 10th page), a reader UI (the spike has none).

## 3. Build and test (host)

**Run `xoreader/test.sh` before every commit that touches `xoreader/`.** It builds the host tools, checks that the engine uses no CrossPoint header, checks `BuiltInSheet.inc`, runs the CSS probe, and compares 1,617 rendered pages (the feature book with and without AA and with three sets of text settings, plus 10 corpus books at `--work 64`) and the page counts with `tests/golden`. It also checks the place of each word in the source, and the frame in landscape and upside down (`xo-render --turn`). It also lays out 60 random books that nobody expects (`tests/fuzz`, pitfall 65). About 75 s; independent parts run at the same time. After an intended change: look at the new pages in `out/test/changed/` (the old feature book pages are in `tests/golden/feature/`), then run `./test.sh --update` and commit the new references with the change. The corpus books and their names are not in git: `tests/golden/corpus.local.txt` lists them on Human's Mac (`tests/golden/corpus.txt` explains it). Without the list, only the feature book is tested.


```sh
# in xoreader/
scripts/build.sh                          # -> build/xo/bin
rm -rf out/cache out/m && build/xo/bin/se-probe --out out/m build/se-probe.epub   # expect 28 passed
build/xo/bin/xo-render --aa --check-x4-planes --out out/m2 --cache out/m2/cache build/se-features/test-author_xoreader-feature-test.epub
                                          # expect "27 pixels differ" (glyph overlaps)
build/xo/bin/xo-render --work 64 --x4-limit 300 ...   # one 64 KB work block, as on the X4; prints the X4 memory estimate
XO_STORE_TRACE=1 build/xo/bin/xo-render --work 64 --check-x4-planes ...  # glyph store use and draw list per page
XO_MEM_TRACE=1 build/xo/bin/xo-render ...             # layout block split: engine object, init buffers, parser
```

A layout change must give the same pages at `--work 64` and `--work 100` on the whole corpus (303 EPUB files; the folder is in `xoreader/NOTES.local.md`).

**The page check** looks for pages that are wrong, not only different: `scripts/check-pages.py FOLDER` runs `xo-check` (its first lines explain the kinds of faults) at 10, 14 and 20 pt. The complete library takes 9 to 14 minutes (3.4 million pages). The report and a picture of the first fault of each kind and book are in `out/check/`. It has names of books: not for git. Run it after a change of the layout, and compare the table at its end. The complete library is not part of `test.sh`, but `test.sh` runs `tests/page-check.sh`: three test books at three sizes, where no serious fault is allowed, and counted words that must all be on a page (`css21.epub`, chapters "narrow" and "numbers").

## 4. X4 device

Warning: Flash only the app at 0x10000. Do not erase or write other regions. The bootloader, partition table and NVS must not change.

| Item | Value |
|---|---|
| Device | Xteink X4: ESP32-C3, 16 MB flash, SSD1677 800×480. No unlocker needed. |
| Port | `/dev/cu.usbmodem*` |
| Full flash backup (verified) | `out/x4-backup/witch-reader-full-2026-12-20.bin` |
| CrossPoint 2.1.0 app (baseline) | `out/x4-backup/crosspoint-2.1.0-x3-x4.bin` |
| SD card | `/fonts/<family>/*.ttf` or `.otf`, `/fonts/words/*.words`, `/xo/book.epub` (sample book), `/.crosspoint/xo/b/` (caches); older firmware does not find these caches and makes its own. Stage with `scripts/stage-x4-sd.sh`. |

Flash and read the log:

1. Build: `~/.platformio/penv/bin/pio run -e xoreader` in the repository folder.
2. Make sure that no log recorder holds the port: `lsof /dev/cu.usbmodem*`.
3. `xoreader/scripts/x4-session.sh NAME .pio/build/xoreader/firmware.bin` flashes the app at 0x10000 with `--no-stub` (about 1.5 minutes) and records to `out/x4-backup/NAME.log`.
4. Send keys with `xoreader/scripts/x4-keys.sh` (see above and pitfall 36).

Log tags: `[MEM]` heap, `[LAYOUT]` a layout that the reader waits for, `[PREP]` background work, `[PAGE]` page drawing with the glyph store use, `[IO]` SD access by kind, `[PANEL]` notes and definitions, `[DICT]` lookups.

## 5. Measured on the X4 with the old test firmware (2026-12-21)

These numbers come from the "spike", with another memory set-up. Section 2 has the numbers of the product. They stay for the limits of the hardware.

| Item | Value |
|---|---|
| Heap at boot | 252 KB free; one free piece of 114,676 B. About 200 KB after display and SD. |
| Work block (layout and drawing) | 64 KB. Layout peak 37–42 KB. |
| Lowest free heap while reading | 54–64 KB (was 13.5 KB with a 100 KB block and no extraction) |
| Book open | 0.16 s; 0.73 s the first time (CSS files extracted once) |
| Book open to first chapter ready | 0.05–0.4 s more (was 29 s for whole-book layout) |
| New chapter, first time | box after 0.59–0.65 s, then unzip 0.08–0.4 s + layout 0.3–3 s (5.2 s for the imprint, see to-do 3); new page 1.5–4 s after the press. Later: from the SD cache in about 50 ms. |
| Forward turn to a prepared page, AA off (default) | press to refresh start 0 ms, page done 0.59 s (one fast refresh). |
| Forward turn to a prepared page, AA on | press to refresh start 0–1 ms. Page done 0.82–0.87 s: B/W refresh 585 ms, gray passes 60–90 ms (also on Vietnamese and other-script pages, was 0.8–1.2 s before the 2-bit store), gray refresh 145 ms, restore 30–47 ms. |
| Full refresh (every 10th page) | 1.8 s refresh, about 2.05 s turn |
| Image page, first visit | about 1.4–1.5 s (decoded once to a `.lvl` file) |
| CrossPoint 2.1.0 for comparison | free 91–96 KB while reading, refresh 470 + 144 ms |

## 6. Pitfalls (read before you change anything)

1. **esptool needs `--no-stub`.** With the stub, large reads fail with "Serial data stream stopped".
2. **A log recorder holds the USB port.** Flashing then fails with "multiple access on port". Stop the recorder (your own task or process only), then flash.
3. **The X4 heap has one large free piece (114,676 B).** Allocate the work block first. A smaller block taken first breaks the piece, and the spike boot-loops with `std::bad_alloc`.
4. **Layout, extraction and page drawing share one work block.** Close any open or prepared page (`reader->endPage()`) before a layout or an extraction. The spike does this in `prepareNext()` and in `loop()`.
5. **The glyph store takes the rest of the work block.** It keeps glyphs packed at 2 bits; the first pass unpacks one glyph at a time and the draw list keeps the packed copy (`CpFamily::packedFor`). Empty glyphs (spaces) are not recorded, or the list stops. Anything else allocated from the block (the draw list, image decode) makes the store smaller. If the store is too small, the draw list stops and the gray passes become 3–10 times slower. Check `[PAGE] … draw list used` after a memory change. This caused a regression once (a fixed 24.5 KB draw list at 64 KB).
6. **Host sizes are not device sizes.** Pointers are 8 B on the host and 4 B on the X4, so host arena peaks and store caps differ. Confirm memory changes on the X4.
7. **expat uses the heap (10–14 KB), outside the arenas.** It is counted in `XmlSax::heapPeak()`. Parse chunk 512 B.
8. **Extracted files are keyed by the entry and the book file size, not by the settings.** Name `x_<hash>.bin` in the cache folder. A copy is valid only if its size equals the entry's uncompressed size.
9. **Bump `kLayoutRevision` (`engine/FreeInkBook/src/cache/PageCache.cpp`) after a layout change.** Old caches are otherwise reused. On the X4 this is also the way to force a cold layout.
10. **After a move of the repository folder,** delete `.pio/libdeps/xoreader/*.pio-link`: PlatformIO keeps the old paths there and stops with "'NoneType' object has no attribute 'metadata'".
11. **CSS parsed through the inflater needs about 43 KB more scratch.** Extract CSS before parsing. Without this, a large compressed CSS file lost rules at a 64 KB block (`corpus-10`: 2,576 pages instead of 2,310).
12. **The built-in stylesheet is generated.** After a change to the built-in CSS or to `CssDecl`, run `scripts/gen-builtin-sheet.sh`. Stylesheets store declarations packed by byte position in `CssDecl` (`packCssDecl`), the generated one too.
13. **Reader mode on the display does not change the 585 ms refresh.** CrossPoint's logged 470 ms most likely does not include the SPI transfer.
14. **Feedback must come fast, or the user presses twice.** A second press before the new page shows is dropped (rule below). With slow feedback, the user thinks the first press was lost. Show something within about 0.6 s.
15. **Input rules (the user's choice):** a press before the new page is visible is dropped. One press during the gray pass is kept and turns the page next. A burst gives one turn.
16. **Edit scripts must assert that the old text occurs exactly once.** Unchecked edits once failed silently, and the old firmware was flashed.
17. **A layout in idle time blocks presses.** The spike runs in one loop: a press waits until the layout ends, with nothing on screen. A layout prefetch of the next chapter caused "stuck" turns after each flash (cold caches). Lay out only on a press, behind the box.
18. **Cold caches make the device feel slow after a flash.** A new `kLayoutRevision` or new extraction file names rebuild every chapter, and a restart empties the glyph cache (first pages draw 230–610 ms instead of under 100 ms). Judge speed with warm caches, and say which state a measurement used.
19. **Background work must keep its progress over a press.** The spike built a chapter in steps and started again at each press, so the box came back every 2 pages. The first version of the chapter preparation did the same (2026-12-22). A paused layout (section 2) is the answer. Test with fast page turns and an empty cache, not only at a slow pace.
20. **Fragmented font files are slow.** On FAT32, SdFat seeks by walking the cluster chain unless a file is marked contiguous. Font files copied into the gaps of deleted files were fragmented, and every first layout and draw with the 34 MB CJK body sizes was 2.4-3 times slower. The spike now rewrites a fragmented font in one piece at boot (`makeContiguous`, SdFat `preAllocate`): about 3 min per 100 MB, once. To avoid that wait, delete `/xo/fonts` on the card before copying new fonts.
21. **CrossPoint leaves less memory (145 KB free at book open).** The engine fits only because open and layout run in CrossPoint's lent frame buffer (`GfxRenderer::FrameBufferLoan` + `buildscratch::claim`, `Reader::setLayoutScratch`), the work block is 40 KB for drawing only, and `XO_SMALL_FONT_CACHE` is on. CrossPoint builds without exceptions: a failed allocation aborts, so check memory before `openWith`.
22. **CrossPoint's render task has a small stack.** 8 KB overflowed in `ZipCatalog` (a 4 KB buffer, now 1 KB). `env:xoreader` uses 12 KB. `[MEM]` logs give the stack left.
23. **`HalFile::close()` (and every HalFile call) asserts when the file was never opened.** Check `if (file)` first.
24. **Mark files contiguous in CrossPoint too** (`HalFile::markContiguous()`). Without it, a chapter layout took 21.6 s and a page draw 2.3 s (pitfall 20).
25. **Vietnamese needs the 4-way font caches and the U+1EA0-U+1EFF dense kerning classes.** Toned letters above U+0250 were a binary search in the font file (about 8 reads) at each class-cache miss, and 2-way caches thrashed on about 650 glyph keys: 7.3 times more font reads (host, Book V).
26. **The `[IO]` log lines give SD time by kind (font, book, cache) for each layout and page draw.** Use them before guessing where time goes.
27. **Allocate the engine's blocks, then free them at reader exit (`ReaderActivity::onExit`), not in a destructor.** The home screen put its objects in the gaps between the blocks and the largest free piece fell from 114 KB to 45 KB; the next book did not open.
28. **A failed allocation aborts CrossPoint (no exceptions).** Every large engine block goes through `Reader::setAllocCheck`; a book that does not fit shows an error ("invalid book").
29. **Two agent sessions must not flash or build at the same time.** A forked agent once built in the same `.pio` folder, and a link failed.
30. **After a block is made smaller, make its arena smaller too.** The book block was shrunk with `realloc` but its arena kept the old size: the stylesheet was written into freed memory, and the X4's heap was corrupt ("largest piece 16 MB" in the log). AddressSanitizer does not see this case, because its `realloc` always moves the block.
31. **Reference lists must not depend on the locale.** `tests/golden/pages.sha256` is sorted with `LC_ALL=C`; another sort order once showed 316 changed pages that were equal.
32. **Cache files are written under a temporary name and renamed when complete.** On FAT, a file that a power loss cuts off while it is rewritten in place can stay broken for good (CrossPoint issue #2275).
33. **An empty object file breaks the link, not the build.** A stopped PlatformIO build left 0-byte `.o` files in `.pio` and in `.cache`; the next link reported missing symbols of unrelated code. Delete the 0-byte files in both folders and build again.
34. **Never write `fonts.bin` or `glyphs.bin` from empty caches.** The writer replaces the file. Check first that the caches are in use (`layoutCachesInUse`).
35. **Fonts:** `.cpfont` files come from `fonts/build.sh` or the page (`fonts/page.sh`): the same code, the same bytes. The output must stay byte for byte the same for the same sources (`tests/golden/fonts.sha256`): the golden pages use it. The fonts use autohinting and darker edges, so about 84 % of ink pixels are black. The pixels depend on the version of FreeType, on HarfBuzz in it, and on `BEZIER_USE_DDA` (`fonts/wasm/build.sh`).
36. **Never send blind keys to the X4.** (And no files with blind pauses: 6 % of the `CMD:TESTDICT` lines got lost. Wait for each "TESTDICT_OK", then compare the size with `CMD:LS`.) Keys sent during a restart got lost, the next ones opened File Transfer and "Join Network", and the X4 tried a saved Wi-Fi network. `x4-drive.py` now asks for the open screen before each key and drops the rest on another screen. Menus remember their last row: take a screenshot before Confirm (`NEXT`, `CONFIRM` without one set a bookmark on 2026-12-22). A screenshot during background work or a page draw is incomplete or cut at the right edge: wait for `[PREP] end`.
37. **Free the layout's font tables before an image decode.** The decoder takes about 40 KB of heap next to the lent frame buffer. With the tables still loaded, "Prepare Book" left only 17.8 KB free.
38. **The page index of a layout has 8 KB, and large text needs more.** A chapter with more than 640 pages failed at its end, after the complete layout, and showed "20/0". The writer now moves full index parts into the page file (`PageCacheWriter::spillOldestChunk`). Test layout changes with a large size and line height too, not only at 14 pt.
39. **A screenshot shows only the black and white frame.** The gray levels of anti-aliasing are not in it: ask Human how a page looks.
40. **Low memory: the limits.** `Reader::setMemoryLeft` tells the engine the free heap. Below 24 KB a stopped layout ends instead of a pause (its pages stay), below 72 KB an image decode goes without the stylesheet, and below 12 KB no further chapter is laid out ahead (`prepareAhead`). The `[PREP]` and `[LAYOUT]` log lines end with the lowest free memory of that piece of work: look there first. `Min Free` is of the whole time since the start.
41. **An XML pass outside the layout takes 10 KB of heap.** Give it a pool in the lent block (`ScanPool` in `extractChapterFiles`). The search for images did not, and took Book E down to 4.9 KB.
42. **On a line, move the pen in 1/16 px and round only the position of a run.** Whole pixels for each word and space added up: with 15 words, a justified line ended 6 px too far to the right (`placeLine`, `emitSeg`).
43. **Test with a book of many files.** Book Q (384 files, 127 chapters, about 240 images) needed 60 KB for its lists. Then about 10 KB stayed free: notes did not open (the reader jumped to the note file), the font tables did not fit, and a page took 0.5 s to lay out. No corpus book showed it. `tests/many-files/make.py` makes such a book for `test.sh`.
44. **A layout without font tables has no kerning, and nobody sees an error.** `CpFamily::layoutTables` now takes the tables of another style when memory is short. When there are none, `tablesMissing()` ends the layout, and its pages are not kept. Host test: `XO_FONT_TABLES=N`.
45. **"glyph store 0/0 B" in a `[PAGE]` line means a slow page** (0.5 s more, and 1.2 s more with smooth text): its data did not fit in the front of the work block. The page block (`pageBuf_`) prevents it. Look for it with a Vietnamese book: short words make many runs.
46. **After a deletion of the cache, give the place in the text to `saveProgress`**, not only the page number: the new pages can be different ones.
47. **A file that is open costs nothing; a search by name reads the folder from its start** (70-170 ms with 750 long names in one folder). A new kind of cache file with many files needs a folder and a short name in `cache_names.h`. `SdCacheStorage` keeps the last 3 files open and asks an open file for its size. Before, each page asked for the size by name, and the search for images in Book Q took 3.5-5 s for each chapter (now 0.3-0.8 s; the whole book 100 s, before about 520 s with the writes of the images). Count the `reading NAME` lines in the log.
48. **The reader menu keeps its last row while the book is open.** The second `CONFIRM NEXT CONFIRM` opens another entry than the first one: it set a bookmark on 2026-12-23.
49. **An entry of `BookIndex` is valid for the next 3 lookups only.** Copy it (and its name) when more files are looked up in between, as `startBuild` and `openNote` do.
50. **A size that a glyph changes must not stay for the next one.** The old Python font build drew small caps from capitals at 83 % of the size, and then "ff" and the figures in italic at the same 83 %. A comparison with a second implementation found it.
51. **Two sessions of Claude in one folder disturb each other** (2026-12-22: staged files, reference pages, fonts in `out/`). Look at `git status` before each commit. Use `git worktree add .claude/worktrees/NAME` for the second one. It needs the submodule, `out/fonts` and `tests/golden/corpus.local.txt`.
52. **A layout can get too large for the lent block, and only the X4 shows it.** Each new feature made the layout engine larger. At 47.7 of 48 KB, chapters with tables or many images had 0 pages. The second set-up (the tables in a block of their own) had a size that nobody had changed. Now a `static_assert` limits engine and tables to 42 KB, the block gets its size from `ChapterLayoutSession::bufferBytes()`, and `test.sh` runs the second set-up (`XO_LENT=48000`). Look at `peak` in the `[PREP]` lines after a change of the layout: at most 46.1 KB in the worst chapters.
53. **A list with a limit loses data without a sign.** A paragraph kept 6 links (125 of 632 books have more), 96 changes of style, 3 KB of text. Now a full table sends the complete lines to the page, and the last line stays (`flushAndContinue`, `moveTextToStart`). Use the same way for a new limit, and test it with the chapter "long" of `css21.epub`. The limit of 112 lines for a paragraph lost the end of long paragraphs in 96 books, mostly at 20 pt: `flushParagraph` now places such a paragraph in parts (chapter "narrow").
54. **`pngle_feed` can leave bytes.** They must come again before the next ones, or a PNG with many parts fails when a read ends in a header. Other decoders with a "consumed" result work in the same way: look at it.
55. **The firmware does not use the engine's copy of expat, but CrossPoint's `lib/expat`** (another version; `XO_EXTERNAL_EXPAT`). Do not patch expat. Build the firmware before a commit, also for a change that the host tests cover.
56. **Technical books are a test of their own:** many font sizes and styles, small images in lines, tables, code. With tables for 6 styles, a chapter read font tables 2,584 times (3.8 s). The number is in `platformio.ini` (`XO_MAX_STYLES`), not only in `CpFont.h`. The `[IO] prep` line has "tables loaded N times": a high number is a warning.
83. **Compare what a picture shows, not only its place.** Pages with blurred or empty pictures passed all tests for days. `tests/images/compare.py` decodes made pictures and compares them with Pillow; `--books LIST` does it with each picture of a library (28,607 in 2 minutes, 0 wrong on 2026-12-25). Its first run found a loop of 5 minutes in large interlaced PNG files.
85. **A stopped read looks like a damaged file.** A press during a decode ends its reads, and the decoder says "cut file". The first version then stored the sign for a broken picture for always. `readFailed_` (set where all reads pass) prevents it: after a stop or an error of the card nothing is stored. The random stops in `test.sh` found it.
86. **A stricter test on real books finds what made cases do not.** The 15 books with formulas or missing pictures showed two old faults: a run had room for `(letters + 4) / 2` jumps in the source only (`placeStepsIn`), and a page that starts inside the description of a picture took its place from there (`firstPlace`).
87. **The complete library finds what `test.sh` does not: run both checks after a change of the layout.** On 2026-12-26 (643 books): boxes without their frame on their last page (an empty heading in the box marked a place before the lines, `keepLines`), and 33 pages with only invisible spaces (`noInk`, now also at the end of a chapter, before a page break, and when a title moves away). Pages: `scripts/check-pages.py`. Places: `xo-panel --places` and `tests/places.py --formulas` for each book, 91 million words, 5 wrong, all of them F̃( in one book.
84. **One run can only count its places forward.** Where the text has more characters than the source (a generated space), the next word can have a lower place: the run must end there (`countsAgain`), and a page that starts with a generated character takes the place of the next real one (`firstPlace`).
88. **"Prepared" was not written for each chapter.** A chapter without images counts as prepared at the end of its layout, but `ready.bin` did not get its bit, so each start looked at its pages again. `setReadyBit` does it at both places now, and `xo-render --interrupt` compares `unpreparedChapters()`.
89. **A list that follows its selection asks for it once for each drawing** (`ListNav::requestSelection`), not in the function that builds the screen. That function runs again for each correction, and the request undid the correction: in landscape, the selected row stayed outside. Test screens with two lines for each row in landscape.
91. **A heap block of the layout engine must be in `LayoutEngine::heapBlocks`.** A paused layout that is dropped runs no destructor: its memory is in the swap file. Four blocks were not in the list, and each exit from a book with a paused layout lost 4 KB (all fonts, found 2026-12-29). Look at "reader enter: free" in the log from book to book.
92. **A large job at the opening of a book needs its memory before the engine takes it, also after an update.** The index of a TTF font from an older build was made again behind the 24 KB block, and the X4 stopped (`bad_alloc`). Check with the version of the file, not with its presence.
93. **An `EXPECT Home` in a test waits when the X4 opened the last book after its start.** Use `CMD:FONT family|pt|weight` and `CMD:BOOK path`: they work on every screen.
94. **A press during a refresh must not get lost in a selection.** `XoPanelActivity` dropped each press until the refresh ended (0.5 s): 6 fast presses moved the selection 2 words, and Human had to press twice (found by Human, 2026-12-29). Moves wait in `moves_` now, and all of them make one drawing. Back and Confirm are still dropped, and moves too while a note or a definition opens. The slow test keys did not show it.
95. **A test run without its font looks fast.** The index of a font did not fit into memory, the X4 used Noto Sans without a word, and each number was too good. A summary of a test must stop at "not enough memory" and "0 sizes". And count the card reads of a page, not only its time: known letters were looked up twice, and a Chinese page with more than 12 KB of data (a run for each character) went the slow way without a block for its letters (1.3-4 s).
96. **What loads on demand is missing in the first question.** The layout asked for the word list of Thai before it asked for a letter, so the first Thai paragraph of a book had no word list, and other line ends after the next opening. `strange.py --mixed` found it by comparing the pictures of two openings. The sequence of the fonts counts too (`CpFamily::Asked`): there is room for 7. And a danda that stands alone took any Indic font in use: a box on the first page, the sign after the next opening. An answer of `memberFor` must never look at the fonts in use.
100. **A test of places does not see wrong pictures.** The layout tables of a TTF moved the place of the images, and each word was at its place to the pixel, with garbage as letters. The first screenshot of the X4 showed it. `parity.py` compares the ink now. Look at a picture before the word "works".
101. **The letters of a menu are memory too.** The title on the home screen had loaded a font, and the book of Text Settings opened with 69 KB free in place of 91: the sample for Arabic failed, with 7 KB at the lowest moment. What a screen loads on demand must go before a book opens.
105. **A cache must know what its answers depend on.** The widths of letters were asked before the language of the book was known, and “ kept the width of Taiwan in a Japanese book (`CpFamily::forgetForms`).
106. **After a new field in `CssDecl`, run `scripts/gen-builtin-sheet.sh` before anything else.** The built-in sheet stores the fields by their place.
103. **Count the reads of the card on the Mac before the X4 gets a new index.** The first version of the regional forms took 409 s there (454,657 reads), and 19 ms on the Mac. Human saw an X4 that "is stuck on loading". `XO_TTF_SMALL=1 XO_TTF_TRACE=1 build/xo/bin/ttf-dump FOLDER CACHE 14 0` prints the reads: one takes 0.8 ms on the X4, one write 3 ms, also a short one. Walk through a table of a font once, from its start to its end. Never search it for each character.
104. **A new content of a file needs a new version number, also between two test builds.** The X4 read the index of the build before.
107. **A fallback needs its memory before the failure.** A font that failed left no room for the index of Noto Sans, which an update had made old: the sample was empty, and the damaged font stayed selected. The first test passed, because Noto Sans had its index. Test each fallback directly after an update too.
117. **A number that names page files must not contain more than the pages need.** The version of the letter pictures was in it: a new look of the letters would have thrown away the prepared pages of each book. The log of the X4 showed it (`writing s0048`), no test did.
120. **A limit in the code must say when it is reached.** Three silent limits made fonts wrong for months: tables with more than 255 classes of kerning were left out ("no font has so many": Source Serif 4, Ubuntu Sans), the 65th kerning table, variable fonts with more than 8 axes had no weights at all (Roboto Flex), and a font that needs more than 255 classes in our own table got no kerning (Voltaire). Now the values are rounded to 1/256 of the size, then to 1/128, and only then letters are left out; all else is decided by memory and time (`Effort`). Compare each font with HarfBuzz, not only Bitter.
122. **Compare the free memory with the last measurement of the same book.** It fell by 8 KB in one day, and each step looked good alone. A list with an entry for each file on the card grows with the card of the reader.
125. **A mark on the page: judge it on a page whose text goes to the edge, with the frame of the device drawn** (Human, 2026-12-31). On the first page of a chapter each mark fits. The panel is larger than what one can see: 9 px at the top and 3 px at the sides are behind the frame of the X4.
124. **After `pushOverlayRefresh`, call `settleOverlayRefresh` before anything else uses the frame buffer.** Else the display compares the next page with a wrong picture, and the menu stays on the glass. A screenshot looks right: Human found it (2026-12-31).
123. **`onExit()` runs with the RenderLock held** (`ActivityManager::exitActivity`). A `RenderLock` there waits for ever: the X4 shows its last screen and does not answer (2026-12-31, "Save" of a clipping). The first test had only opened the screen, never left it.
121. **A test of the highest point does not see the letter below it.** `heights.py` compared m, n and u, and left out "i", because its top is a dot. Ask for each letter group: what does this test not look at?
119. **Make the test strict before you say "clean".** The first height test looked at tops of small letters and capitals, and Claude reported 146 wrong letters. With small capitals, figures and bottoms, the same fonts had many more faults. And check a new measuring program first: a wrong table of gray steps gave false distances for an hour.
118. **Do not write new references before the reason of each kind of change is known.** The lines for round letters also moved strokes in Chinese characters, and 201 changed pages looked like the wanted change. `TtfFamily::groupOf` limits the lines to Latin, Greek and Cyrillic now. To prove such a limit, compare the picture of each character with the old engine (42,681 the same).
116. **Measure the letters that Human names, in the style that Human reads.** Claude measured "o" and "n" in regular, found nothing at 14 pt, and explained other sizes. The fault was in "r" and in italic. Ask for the word on the page first.
115. **Draw the screen again before a "Loading" box.** The engine borrows the frame buffer, and it is white after that: the box stood on an empty screen for up to 30 s. `drawScreen()` in Text Settings, `redrawPageXo` in the reader and `drawPage` in the panel come first. The X4 cannot send a screenshot while it makes an index.
114. **Ask for the largest free piece, not only for the free memory.** The X4 stopped with 12 KB free, because no piece had 2 KB. Drawing a Chinese letter needs up to 23 KB in one piece: with 53 KB free it failed without a word, and letters were missing. `lettersMissing()` opens the book once again then: the memory is whole after that.
113. **Each font keeps its tools.** After a page with ten fonts, ten open files and ten drawing tools took 44 KB. With less than 56 KB, one font at a time has them.
112. **A closed font can still be in use.** The shaper had the tables of a font that the fallback had closed (found with `tests/memory/run.sh`, not on the X4). `rest()` drops the shaper first.
111. **What a page does for its fonts, a panel must do too.** A note with Chinese in a book without Chinese showed boxes: only the reader looked at `wantsFonts()`. `XoReaderBook::readyFonts` does it for notes and definitions now, and a note adds its scripts to `kinds.bin`. It appears only when the index of the font is missing, so directly after an update. To test it on the X4: move `/.crosspoint/xo/ttf/<folder>` away with `CMD:MV`. Test: `tests/cjk/notes.sh`.
110. **A dropped press looks like a slow device.** "To that word, and open it" lost the second press, because the refresh of the move takes 0.5 s (pitfall 94 repaired only the moves). `XoPanelActivity::keeps_` says which presses wait: after a move all of them, after a closed panel or the start of a clipping only moves, because a second Back or Confirm would leave or end it.
109. **A press of a remote control or of a test key lives only from its place in `loop()` to the next `update()`.** A check directly after `mappedInputManager.update()` sees only the real buttons. Put it directly before `activityManager.loop()`.
108. **"Min Free: 343" in a log can be a cut line.** The recorder writes its own lines into those of the X4. Compare with the next line before you look for a fault.
102. **What a font brings along belongs to this font.** A Thai font that a reader chose for Arabic also brought its word list, and the line ends of Thai text changed at the moment when it was loaded. `Words::member` binds a list to its font. `strange.py --mixed --ttf` found it after 76 books: fonts for the wrong script are a good test.
98. **`XoReaderBook::get` runs at each page turn.** A question about the fonts on the card took 14 ms there (28 families, 20 kinds), and the `drawn in` time does not show it. The log line `N ms before the drawing` does. Human felt it before Claude measured it (2026-12-30).
99. **Text Settings saves each change at once, also a change by a test key.** On 2026-12-30 a test left 22 pt, so the next keys went over the end of the list and changed another setting of Human. Write down the settings before a test, look at the screen before each `CONFIRM`, and restore them.
97. **Do not build into a folder while a test runs from it.** The test then mixes two programs. Give a long test a copy (`--bin`).
90. **In the Library, "Up" on the first row goes to the last row, not to the tabs** ("Back" goes there). After "Refresh Library", the selection can be somewhere else. Take a screenshot before each `CONFIRM`: two books of Human opened by accident on 2026-12-26.
67. **`xo-panel` and `xo-render` keep page files in their output folder.** After a change of the layout without a new `kLayoutRevision`, they show the old pages, and the change seems to do nothing. Raise the revision first, or use an empty folder.
81. **A page that is full before its last line must count its lines again.** The loop that places a paragraph took the number of lines for a whole page. When the words of a page ran out first (304 runs, or 7 KB of text), the rest went to the next page, and that page ended there: every second page was nearly empty. All books had this fault at 8 pt. Test: chapter "many" of `tests/bidi/make.py`.
82. **A flag for "this character needs X" must survive the reset of a new paragraph.** `notePlace` clears the state when the first character arrives. A paragraph of one Arabic letter lost its flag this way (`indicNext_`).
80. **A line is not always in reading order.** In a line with two directions, words can touch that have a space between them in the text, and two pieces of the same direction can have an invisible border between them. Compare with another program (`tests/bidi/order.py`): its first run found both faults, although all 953,655 cases of Unicode passed.
78. **The measurement and the drawing of a line must use the same kerning.** The measurement moved two letters together over the border of two elements (`<abbr>G.</abbr>’s`), the drawing started a new run there and did not. `sameFont` decides for both now. A pair in two fonts has no kerning.
79. **A comment can stand anywhere in CSS.** `{ /* title */ text-align: center }` lost its first property in 277 of 643 books, and no test saw it: the pages looked plausible. The comparison with KOReader showed it. Also: names and units have no fixed case, and a px, pt or rem does not grow with the font size of its element (`kCssOfRoot`).
77. **A silent log is not a hang.** On 2026-12-24 the USB connection stopped, and the X4 went on: its log ring in RTC memory (`logMessages`) had two more minutes. Look at the screen, or ask Human, before a restart. The debugger (PlatformIO package `tool-openocd-esp32`, `board/esp32c3-builtin.cfg`) reads the memory over the same cable, but a connection of gdb makes a reset. Use the telnet port 4444 with `halt` and `dump_image`.
74. **A file that is right on the Mac can be unreadable on the X4.** On 2026-12-24 the X4 could not load the 10 pt Bitter file, and each byte of it was correct on the Mac. FAT32 entries have 4 reserved high bits that a driver must ignore. SdFat 2.3.1 did not: it took such an entry as the end of the file, called a file in many pieces contiguous (reads then came from other files), and an append or a deletion cut the chain. Human's card had 477 such entries. Repair: `scripts/sdfat_patches/0004-ignore-reserved-fat32-bits.patch`, test: `test/xo_sdfat/run.sh`. Before a guess about a damaged card: `diskutil verifyVolume`, a byte comparison, then the raw table (needs `sudo`).
75. **A slow step can hide in a library, and look like normal card work.** `write 6/2986 ms` was in the logs for days: 6 writes, and 3 s of search for a free block. Divide the time by the count: more than 60 ms for one access is not normal. SdFat has five patches now (`scripts/sdfat_patches/`). `patch_sdfat.py` applies them in sequence to a copy and compares the bytes. Test: `test/xo_sdfat/run.sh`.
76. **A generated table can lose its end without a sign.** The generator of the built-in stylesheet had room for 48 rules. New rules for headings took the place of the last ones, and `<pre>` lost its line ends. It stops with an error now. The page check did not see it: look at a page of code after a change of the stylesheet.
73. **A library that PlatformIO builds with `-O2` costs flash.** The shaper grew by 36 KB when its new `library.json` had this flag. Compare the `Flash:` line before and after a change of a library.
72. **Look for each place that copies or walks a run** when its form changes: page file, repeated table header, a heading that moves to the next page (`down`), kerning, glyph requests, words, `xo-check`. The move of a heading was forgotten, and only the strange books showed it.
71. **A full disk looks like a fault of the engine** (other page counts, "No space left"). Pictures of complete books take gigabytes: delete them after the look, and check `df -h` before a long run.
69. **Nonsense finds faults in ordinary text.** The hostile test for separate marks (`tests/marks/strange.py`) found faults that have nothing to do with marks: a fraction removed the words before it, when the paragraph before ended with a number at the same offset (`tests/fractions.py`), a paragraph that starts with a fraction had all places wrong by one, and "ﬁ" stored as one character moved the places after it. 946 real books and 1.4 million checked words did not show them.
70. **A state that belongs to a paragraph must end with it.** `digitRunEnd_` was compared with the length of the text, and an old value matched in a later paragraph. Reset such a value, or check that its run is not empty.
68. **Only the main loop may look at the buttons (`buttonContactClosed`).** When two tasks measure them at the same moment, the ADC driver refuses one, the value stays 0, and the SDK reads 0 as a pressed button. The gray step stopped without a press after chapter changes, and a picture kept black where it needs gray. The render task reads a flag (`xoStop`) that the main loop sets in `noteInputXo`.
62. **A place in the page data does not mean that the reader sees the text.** `tests/places.py` found 0 wrong words, but lines of 4,000 px left the page. `xo-check` compares the ink with the page. It needs an empty cache: pages from a cache have no `lineProbe` data (it stops with "no line was compared").
66. **A space has the style of the text it stands in, not of the next word.** Its width was measured with one style and placed with the other: justified lines with italic or bold words ended 3 px too early or too late, in 200 books. The page check showed it only when a word had letter spacing.
65. **Books that nobody expects are another test than a library.** `tests/fuzz/run.py --first N --count N` makes books with random structure, CSS, scripts and damage (`tests/fuzz/make.py`), with counted words, and runs them with the memory checker (200 books in 35 s; build first: `BUILD_NAME=asan`, see `test.sh`). On 2026-12-23 it found what 643 real files did not show: a heading at the end of a chapter was on no page (`finish` moved it to a next page), a chapter of more than 4,096 pages showed nothing (now 32,768: 6 MB in one file at 20 pt), an endless loop of `orphans` and a repeated table header, a line higher than the page dropped the rest of its paragraph. A rule that moves content to the next page needs a guard: it moves once.
64. **Prove a new test on the engine from before the repair.** The first test for the lost text passed there: old-style figures take 3 bytes, so the text was split at 2 KB before it had 112 lines (`git archive OLD | tar x`, build, `tests/page-check.sh OLD/build/xo/bin`).
63. **A space at the end of a line needs no room.** It counted, and a word that fitted went to the next line. Then `evenLines` found fewer lines than the first pass and gave up for the whole paragraph. Lines with wide gaps: 12 % fewer without it, books about 1 % shorter.
61. **A limit on a cost makes bad choices equal.** In `evenLines`, one word alone on a line and two words with a very wide gap both had the highest cost, and the word stood alone with an uneven edge. One word alone now always costs more. Seen first at 20 pt: test large text.
60. **On the X4, count card accesses and divisions first.** A read or write costs about 1 ms, however short, and a search by name 10-20 ms. A 64-bit division costs more than 100 steps. The images were slow because of these three, not because of the decoder.
59. **Look for chapters with 0 pages in the log of a test** (`NO PAGES`, and the count in the line `[PREP] book N ready`). On 2026-12-23 one chapter of 950 had none at the first try, because its text file was not unpacked (the first cause is not known: the log names the step now, and there is a second try). A summary script had counted it as image work.
57. **Test with the complete library, not only with the 10 books of the corpus.** 632 books found the faults 53 and 54, and the damaged chapters: page counts, places in the text, `--interrupt`, 18 pt, the memory checker, and random pages to look at. The last run (2026-12-23): 960,376 pages, 2 chapters without a file, no other fault.
58. **A rule for a wide window can be wrong on a small page.** % margins on `<body>`, equal `<col>` widths, side margins of 35 %, justified headings: the engine follows the book, but keeps a width of 8 em for the text and the longest word of a column.

## 7. Working agreements with the user

- **Be prepared for the worst (Human's rule, 2026-12-24).** The firmware is a product in use: it must survive the first book of a person that nobody tested. A new feature or repair is complete only after a hostile test of its own: input that no reasonable book has, all limits (one below, at and above), the feature mixed with all others, broken files, stops at random moments, the memory checker, and the memory of the X4. No crash, no endless work, no lost word, no wrong place. Prove the test on the engine from before the repair. Then add it to `test.sh`.
- Talk and write in STE (Simplified Technical English). Refer to the user as "Human" and to the agent as "Claude".
- Ask with the Ask tool. Implement only after an explicit approval of a plan.
- Conventional Commits. One commit per step group.
- A message that starts with `q:` asks for an answer only: no file changes.
