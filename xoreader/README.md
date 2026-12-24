# XOReader

XOReader is a custom firmware for Xteink-class e-readers. It focuses on typography and on the pleasure of reading.

Status: it runs on the Xteink X4, inside a clone of CrossPoint (this repository). This folder holds XOReader's own part: the book engine, the reader core, the host tools and the tests. It uses no CrossPoint code. `../CLAUDE.md` has the present state, the measurements and the pitfalls.

## Simulator

The simulator runs XOReader's book engine (from FreeInkBook) and the FreeInk SDK's font code (FreeInkFont) on a computer, with Xteink X4 settings.

| Tool | Use |
|---|---|
| `build/xo/bin/xo-render` | Lays out an EPUB and writes the pages as PNG files, with a JSON report |
| `build/xo/bin/xo-sim` | A 480 × 800 SDL2 window: arrow keys turn pages and chapters, `M` changes the render mode, `S` saves the page |
| `build/xo/bin/se-probe` | Checks how the engine applies Standard Ebooks CSS |

```sh
git submodule update --init
scripts/build.sh                 # needs C++17; xo-sim needs SDL2
fonts/build.sh                   # the .cpfont fonts (downloads the source fonts once; see fonts/README.md)
scripts/run-sim.sh --size 14 book.epub   # body size in pt (default 14); hyphenation off (--hyphenate); black and white (--aa: 4 gray levels)
tests/se-features/build.sh               # SE feature test book: lint, build, render (needs the se toolkit)
scripts/render-corpus.sh         # a report over a folder of EPUBs
```

## Goals

| # | Goal | In one sentence |
|---|---|---|
| 1 | **Faithful** | A page looks as the book's author and designer made it. |
| 2 | **Delightful** | The device feels like a powerful e-reader: page turns are snappy, chapter changes are seamless. |
| 3 | **No surprises** | No text is lost, and every function works on every word. |
| 4 | **Customizable** | The defaults show the book faithfully, and readers can tune it to their taste. |

[FEATURES.md](FEATURES.md) shows what a reader gets that CrossPoint does not have, and where CrossPoint is better. [GOALS.md](GOALS.md) explains each goal: what makes it possible, how it is checked, and what is missing. [CSS-SUPPORT.md](CSS-SUPPORT.md) lists the CSS that works. [FILE-FORMATS.md](FILE-FORMATS.md) describes the files that the engine writes, and the fonts.

The decisions of 2026-12-20 use the first names of the aims: "Correct" is now goal 1, "Fast" is goal 2, and "Delightful" (pleasant also when a book has bad CSS) is in goals 1 and 4.

## Target devices

| Device | MCU | RAM | Role |
|---|---|---|---|
| Xteink X4 | ESP32-C3, 160 MHz, 1 core | About 400 KB SRAM, no PSRAM. About 30–40 KB free while reading. | Primary target. Its limits set the design. |
| Xteink X3 | ESP32-C3 | Same as the X4 | Same binary as the X4 (FreeInk SDK selects the board at runtime) |
| Xteink X4 Pro, X4 Classic | ESP32-S3, 240 MHz, 2 cores | 8 MB PSRAM | Secondary target |

Other FreeInk SDK devices are possible later. They are not in scope now.

## Building blocks

XOReader is built on the FreeInk SDK. The book engine is XOReader's own: either an extended FreeInkBook or a new engine.

| Block | Use | License |
|---|---|---|
| [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk) | **The platform.** Display drivers and refresh, board profiles and device detection, input, battery, power, SD card, frontlight, RTC, haptics, BLE keyboard, networking (SecureNet, OPDS), FreeInkUI for screens, FreeInkFont (the font interface; XOReader adds a `.cpfont` backend to it), icons | MIT (the EPDiy submodule is LGPL-3.0) |
| FreeInkBook (in the FreeInk SDK) | **Book engine: extend it, or replace it.** Good base: streaming SAX parse with no document tree, arena memory, layout-once page cache (`FIBP`), position anchors that survive a settings change, UAX #14 line breaking, a host-tested pipeline. Must change: its CSS matches only the last part of a selector, which breaks Standard Ebooks books; it has no OpenType shaping (XOReader adds it for Indic scripts, ADR 0006). | MIT |
| [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) | Source of proven parts to port: CSS cascade with descendant and child selectors, `.cpfont` converter, `OtShaper` and glyph tokens, page cache with incremental builds, two-pass anti-aliasing, hyphenation tries | MIT |
| [Kobalt](https://github.com/nicoverbruggen/kobalt), KOReader, crengine | Ideas only: book normalization, prose classification, user stylesheets as a cascade origin | AGPL v3, GPL v2. Do not copy code. |

## Design principles

1. **Layout once, read many times.** Lay out each chapter once for each set of settings, and store the pages. A page turn does no layout.
2. **Prepare before the reader needs it.** Pre-render fonts on a computer as `.cpfont` bitmaps ([ADR 0002](decisions/0002-use-pre-rendered-bitmap-fonts.md)). Prepare books while the device charges (as CrossInk does).
3. **Pay for features only where they occur.** About 99 % of words use a cheap path. The rest go through a shaper. See [ADR 0001](decisions/0001-render-text-with-a-hybrid-glyph-path.md).
4. **Settings are CSS, not code that runs after the cascade.** Reader settings become a stylesheet with its own cascade origin, so a specific book rule (for example `hgroup + p { text-indent: 0 }`) still wins where it should.
5. **Classify before you normalize.** Find ordinary prose first. Apply indent, alignment and spacing settings only to it.

## Decisions

| ADR | Title | Status |
|---|---|---|
| [0001](decisions/0001-render-text-with-a-hybrid-glyph-path.md) | Render text with a hybrid glyph path | Proposed |
| [0002](decisions/0002-use-pre-rendered-bitmap-fonts.md) | Use pre-rendered bitmap fonts (`.cpfont`) | Accepted |
| [0003](decisions/0003-extend-freeinkbook.md) | Extend FreeInkBook as the book engine | Accepted |

## Open questions

These questions are not decided. Each one probably needs its own ADR.

1. **Where the FreeInkBook changes live.** [ADR 0003](decisions/0003-extend-freeinkbook.md) extends FreeInkBook. The changes can go upstream as pull requests, into a fork of the FreeInk SDK, or into a copy inside XOReader. Now: a copy inside XOReader (`engine/FreeInkBook`).
2. **Upstream or own code?** XOReader's platform work (drivers, board support, FreeInkUI fixes) belongs upstream in the FreeInk SDK. Decide whether book-engine changes also go upstream to FreeInkBook, or stay in XOReader.
3. **"Offload elsewhere" needs a boundary.** Fonts built on a computer are safe. A layout cache built on a computer is not: it breaks after every firmware update or settings change, and the cache folder name depends on a 32-bit hash of the SD path. Device-side preparation while charging gives the same speed without that risk.
4. **Measurable targets.** The level to keep is the speed of CrossPoint 2.1.0 ([GOALS.md](GOALS.md)). An exact comparison with the same book does not exist. Two more limits are agreed: 0.2 s for a page turn because of background work, and 20 % more layout time for better line breaks.
5. **Faithful features versus the X4 memory.** ADR 0001 is designed for the X4. Its cost on the X4 is not measured yet.
6. **Normalization scope.** Which bad-CSS cases to fix first (body text size, margins, paragraph gaps, colors) needs a survey of real books. A CSS survey of 643 books exists in the research notes.

## Research notes

These notes are the background for this README and ADR 0001:

- CrossPoint: Standard Ebooks compatibility and small caps (private page): where CrossPoint changes a book's CSS, with a fix plan
- From book file to e-ink pixels (private page): the rendering pipeline, line breaking, font features and e-ink refresh, with real Bitter glyphs
