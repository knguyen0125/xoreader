# CLAUDE.md — XOReader

This file tells a new agent (or person) what XOReader is, what is done, how to build and test it, and the pitfalls found so far.

**Rule: keep this file current.** When a change adds a feature, a measurement, a pitfall or an open task, update the matching section in the same commit. Update the "Last updated" line.

Last updated: 2026-12-22 (CrossPoint POC: font memory plan, Book N and long chapters).

## 1. What XOReader is

XOReader is a custom firmware for Xteink-class e-readers that focuses on typography. See `README.md` for the aims and the design principles.

| Item | Where |
|---|---|
| Book engine | `engine/FreeInkBook/` (FreeInkBook copied from freeink-sdk `3b5b9b6`, then changed by XOReader) |
| Original SDK (baseline, do not change) | `freeink-sdk/` (git submodule) |
| `.cpfont` reader (2-bit pre-rendered glyphs, small caps, kerning classes) | `engine/font/CpFont.{h,cpp}` |
| Reader core (book open, layout cache, page drawing) | `sim/core/reader.{h,cpp}` |
| Host tools: `xo-render`, `xo-sim`, `se-probe` | `sim/` |
| X4 test firmware (the "spike") | `device/x4-spike/` |
| Decisions (ADRs) | `decisions/` |
| POC report | `poc/README.md` |
| Test books | `tests/se-probe/` (28 CSS checks), `tests/se-features/` (feature book with a checklist) |
| X4 flash backups and device logs | `out/x4-backup/` (not in git) |

## 2. Status

### Done

| Area | State |
|---|---|
| CSS | Selectors and cascade origins, `:not()`, `:has()` (chapter pre-pass), `[attr^= $= *=]`, `::first-letter` drop caps, `letter-spacing`, `line-height` (book CSS followed; the reader's `--line-height` overrides), % `text-indent`, negative margins, `visibility`. Settings are a user-origin stylesheet. `text-transform`, `sup`/`sub` at 0.75 em, centered blocks, insets, % top margins, lists, tables (borders, whole rows, repeated `thead`), `!important` stored apart. The built-in sheet is in flash (`BuiltInSheet.inc`). |
| Text | Anti-aliasing is a reader option, **off by default** (`Options.antialias`; host `--aa`; X4 `kAntialias` in `main.cpp`). Off: black and white, ink at ≥ 50 % coverage (`FrameFormat::X4Sharp`). On: aa4, 4 gray levels. Size in pt (default 14). Glyph positions in 1/16 px. Hyphenation off by default. |
| Fonts | `.cpfont` read on demand through small caches. Real small caps, old-style and fraction figures, ff/ffi/ffl ligatures (U+EB00 blocks and U+FB00–FB04 from `scripts/figure_blocks.py`). |
| X4 spike | Runs on the user's X4. Per-chapter layout, as CrossPoint: a chapter is laid out only on the press that needs it, behind a "Preparing chapter…" box drawn straight over the frame buffer (shows 0.59–0.65 s after the press). No layout in advance, so a press never waits on a silent layout. The user tested it with warm and cold caches: "it feels fine". Next page prepared and its first pass drawn while idle. Draw list replays glyphs in the later passes (AA on). The page glyph store keeps glyphs packed at 2 bits per pixel (at most 7.4 KB on the feature book, 14.6 KB on Book T). Chapters, CSS and images extracted to the SD cache before use. 64 KB work block. Everything is logged. |

### Product POC: CrossPoint with the XOReader engine

`~/Projects/xoreader-firmware` (local clone of CrossPoint, branch `xoreader-engine`, `pio run -e xoreader`). The engine is linked by PlatformIO symlinks. `src/activities/reader/XoReaderBook.{h,cpp}` opens the book with the engine; `EpubReaderActivity::renderBookXo` lays out and draws pages. On the X4 it reads the feature book: page turns, chapter changes, CrossPoint's status bar and menu. Not done yet: dictionary, clippings, footnotes, KOReader sync, AA, landscape, reader margin and line-height settings.

| Item (X4, feature book, CJK family) | Value |
|---|---|
| Free heap when a book opens in CrossPoint | 145-151 KB (spike: 200 KB) |
| After open (Book V) | 36.6 KB free; lowest while reading 20.5 KB |
| Chapter layout, first time (Book V) | 0.21 s per page (was 2 s with small 2-way caches); about 1/4 of it font reads |
| Layout memory | 36.4 KB peak in the lent frame buffer (48 KB) + 26.5 KB of buffers in the work block |
| Page draw (Vietnamese) | 100-140 ms (was 1-1.4 s); glyph images kept across pages (`Options::keptGlyphStore` 26 KB) |
| Book N (2026-12-22) | Opens with 33 KB free; lowest while reading 12.5 KB. Chapter jumps, end-of-chapter turns and PREV into the previous chapter work. First layout of an 83-page chapter: 15.3 s. Clean run (Delete Book Cache first): cold open 32.5 KB free, end-of-chapter turn into a cold chapter (25 pages) 4.8 s, jump to a 92-page chapter 16.6 s, lowest free 11.7 KB, no crash. |
| Memory set-up | Work block 40 KB (layout buffers, XML parser pool, kept glyph store 26 KB); open, layout and image decode in the lent 48 KB frame buffer; book and stylesheet blocks sized to the book; index block 8 KB (writer only; the reader reads the index lazily); font caches 256 glyph / 1,024 kern slots (4-way, 4 B kern slots), 6 style tables with shared character tables, at most 4 open font files; loop task stack 10 KB, render task stack 12 KB |

Host check of the CrossPoint set-up: `build/xo/bin/xo-render --crosspoint` (lent 64 KB by default, `XO_LENT_KB=48` as on the X4). Text pages must stay pixel-identical to the normal set-up.

**Open work (memory goal: 40 KB free at the lowest point, for endnotes and the dictionary; now 12.5 KB on Book N):**
1. Font style tables load again during page draws after `trimMemory` (about 14 KB). Measure what else draws allocate (after draw: about 18 KB free).
2. Large JPEG images (cover, Book N maps, 240-265 KB files) need about 54 KB to decode and do not show. A decoder that scales down while it decodes is the fix.
3. A long chapter's first layout shows the box for 0.18 s per page (83 pages: 15 s). About 70 % is layout compute.
4. About 25 KB of CrossPoint's own heap use (before a book opens) is not explained yet.
5. The test of Book V after Book N (with Delete Book Cache first) is not done.

Testing on the X4: start each run with reader menu -> Delete Book Cache (it deletes CrossPoint's and the engine's cache), so results are not from warm caches. The sleep timer is off on the user's X4 (Settings -> Display).

Drive the X4 from the Mac: `scripts/x4-drive.py` flashes, records and sends lines from a command file (`CMD:KEY NEXT|PREV|CONFIRM|BACK|HOME`, `CMD:SCREENSHOT`, `SLEEP s`); screenshots are saved as PNG. On CrossPoint's home screen, BACK is "Resume"; in the reader, CONFIRM opens the menu.

### Device state now

The X4 runs the CrossPoint POC (`xoreader-firmware`, `pio run -e xoreader`, commit `c49ca9e9`). To go back to the spike, flash `device/x4-spike/.pio/build/x4/firmware.bin`; to CrossPoint 2.1.0, `out/x4-backup/crosspoint-2.1.0-x3-x4.bin`.

### To-do (in priority order)

1. **Slow first layout of the imprint chapter (5.2 s for 3 pages, cold).** Other cold chapters take 0.3–3 s. Find out why (likely font tables loaded cold during the first layout after boot).
2. **Cold drawing of non-Latin pages.** The first draw of a chapter IX–X page takes 0.75–1.5 s (glyphs read from the SD card). Prepared turns hide it; a press during preparation or a kept press does not.
3. **Back turns are slower.** Only the next page is prepared. Prepare the previous page too, if memory allows.
4. **A press kept during the gray pass (AA on) turns to a page that is not prepared** (+70–350 ms of drawing).
5. **Cold-boot drawing is slow.** After a restart the glyph cache is empty: the first pages draw in 100–600 ms instead of under 100 ms. The cover decode on a cold title page took 4.2 s.
6. **Layout speed.** Cold chapter layout is 0.3–3 s (an advance table is one idea).
7. **AA setting in a menu or settings file.** It is a firmware constant now (the user's choice "Firmware for now").
8. **Write the measured X4 limits into `poc/README.md`.**
9. **ADR 0001 (accepted): hybrid glyph path with a new `.xofont` format and its own converter.** Production quality, with a local `test.sh`. KOReader-like search is not in scope. The X4 limits it waited for are now known (section 5).
10. **Later:** reading position saved over restarts, a book block for very long books (the 642-chapter book needs 140 KB), refresh-frequency setting (the user chose a full refresh every 10th page), a reader UI (the spike has none).

## 3. Build and test (host)

**Run `./test.sh` before every commit that touches the engine, the reader core or the fonts.** It builds both variants, checks `BuiltInSheet.inc`, runs the CSS probe, and compares 1,205 rendered pages (the feature book with and without AA, plus 10 corpus books at `--work 64`) and the page counts with `tests/golden`. About 30 s. After an intended change: look at the new pages in `out/test/changed/` (the old feature book pages are in `tests/golden/feature/`), then run `./test.sh --update` and commit the new references with the change. The corpus books are listed in `tests/golden/corpus.txt` (not in git; `$CORPUS`, default `~/books`).


```sh
scripts/build.sh                          # XOReader engine -> build/xo/bin
VARIANT=baseline scripts/build.sh         # SDK engine -> build/baseline/bin. Must still build: see pitfall 10.
rm -rf out/cache out/m && build/xo/bin/se-probe --out out/m build/se-probe.epub   # expect 28 passed
build/xo/bin/xo-render --aa --check-x4-planes --out out/m2 --cache out/m2/cache build/se-features/test-author_xoreader-feature-test.epub
                                          # expect "27 pixels differ" (glyph overlaps)
build/xo/bin/xo-render --work 64 --x4-limit 300 ...   # one 64 KB work block, as on the X4; prints the X4 memory estimate
XO_STORE_TRACE=1 build/xo/bin/xo-render --work 64 --check-x4-planes ...  # glyph store use and draw list per page
XO_MEM_TRACE=1 build/xo/bin/xo-render ...             # layout block split: engine object, init buffers, parser
```

The corpus is in `~/books` (303 EPUB files). A layout change must give the same pages at `--work 64` and `--work 100` on the corpus.

## 4. X4 device

Warning: Flash only the app at 0x10000. Do not erase or write other regions. The bootloader, partition table and NVS must not change.

| Item | Value |
|---|---|
| Device | Xteink X4: ESP32-C3, 16 MB flash, SSD1677 800×480. No unlocker needed. |
| Port | `/dev/cu.usbmodem*` (was `/dev/cu.usbmodem1`) |
| Full flash backup (verified) | `out/x4-backup/witch-reader-full-2026-12-20.bin` |
| CrossPoint 2.1.0 app (baseline) | `out/x4-backup/crosspoint-2.1.0-x3-x4.bin` |
| SD card | `/xo/book.epub`, `/xo/fonts/*.cpfont`, `/xo/cache/`. Stage with `scripts/stage-x4-sd.sh`. |

Steps to flash the spike and read its log:

1. Build: `cd device/x4-spike && ~/.platformio/penv/bin/pio run -e x4`.
2. Make sure that no log recorder holds the port: `lsof /dev/cu.usbmodem*`.
3. Flash with `--no-stub`:
   `$HOME/.platformio/penv/bin/python $HOME/.platformio/packages/tool-esptoolpy/esptool.py --chip esp32c3 --port <port> --no-stub write_flash 0x10000 device/x4-spike/.pio/build/x4/firmware.bin`
4. Read the serial log at 115200 baud (pyserial from the PlatformIO Python). The spike runs a benchmark at boot and logs `[BENCH] done`.
5. To feel first-time use, build and flash `-e x4-cold` (`.pio/build/x4-cold/firmware.bin`). It clears `/xo/cache` at every boot and skips the benchmark. Flash `-e x4` again after the test.
6. To restore CrossPoint, flash `crosspoint-2.1.0-x3-x4.bin` at 0x10000 the same way.

Log tags: `[MEM]` heap, `[LAYOUT]` each chapter layout with its reason (`boot`, `on press`, `next chapter, cached`, `benchmark`) and unzip time, `[PREP]` page preparation, `[INPUT]` every press decision, `[PAGE]` pass times plus glyph store use and draw list state, `[TURN]` press-to-page times, `[WAIT]` time until the chapter box shows, `[CACHE]` cache cleared (`x4-cold` only).

## 5. Measured on the X4 (2026-12-21)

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
10. **Keep the baseline build working.** XOReader-only code in `sim/` needs `#if XO_ENGINE` guards. The draw list once broke the baseline build without a warning.
11. **CSS parsed through the inflater needs about 43 KB more scratch.** Extract CSS before parsing. Without this, a large compressed CSS file lost rules at a 64 KB block (`corpus-10`: 2,576 pages instead of 2,310).
12. **The built-in stylesheet is generated, and `CssDecl` fields are positional.** After a change to the built-in CSS, run `scripts/gen-builtin-sheet.sh`. A new `CssDecl` field goes at the END of the struct and into `printDecl` in `tools/gen_builtin_sheet.cpp`, then regenerate. `--check` does not catch a missing field: a field added in the middle once shifted every later value (superscripts became underlines) while the probe still passed 28/28. `./test.sh` now catches this.
13. **Reader mode on the display does not change the 585 ms refresh.** CrossPoint's logged 470 ms most likely does not include the SPI transfer.
14. **Feedback must come fast, or the user presses twice.** A second press before the new page shows is dropped (rule below). With slow feedback, the user thinks the first press was lost. Show something within about 0.6 s.
15. **Input rules (the user's choice):** a press before the new page is visible is dropped. One press during the gray pass is kept and turns the page next. A burst gives one turn.
16. **Edit scripts must assert that the old text occurs exactly once.** Unchecked edits once failed silently, and the old firmware was flashed.
17. **A layout in idle time blocks presses.** The spike runs in one loop: a press waits until the layout ends, with nothing on screen. A layout prefetch of the next chapter caused "stuck" turns after each flash (cold caches). Lay out only on a press, behind the box.
18. **Cold caches make the device feel slow after a flash.** A new `kLayoutRevision` or new extraction file names rebuild every chapter, and a restart empties the glyph cache (first pages draw 230–610 ms instead of under 100 ms). Judge speed with warm caches, and say which state a measurement used.
19. **Do not build a chapter in steps on the X4.** CrossPoint lays out a new chapter's first pages, then the rest in the background, pausing for presses. The X4 spike has no memory to keep a half-done build (it needs about 40-50 KB; the lowest free memory is about 33 KB), so every press restarted the build from the chapter start, and at a normal reading pace the box came back every 2 pages. `Reader::buildChapter` (stepwise, partial cache files) stays for later; the spike lays out whole chapters.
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
30. **Fonts:** `.cpfont` files come from `scripts/build-cpfonts.sh` (needs the crosspoint-reader font pipeline). Ligatures and figure blocks come from `scripts/figure_blocks.py`. The fonts use autohinting and `--darken-aa`, so about 84 % of ink pixels are black.

## 7. Working agreements with the user

- Talk and write in STE (Simplified Technical English). Refer to the user as "Human" and to the agent as "Claude".
- Ask with the Ask tool. Implement only after an explicit approval of a plan.
- Conventional Commits. One commit per step group.
- A message that starts with `q:` asks for an answer only: no file changes.
