# Use pre-rendered bitmap fonts

* Status: accepted. TTF and OTF fonts are a second way since [ADR 0010](0010-draw-ttf-fonts-on-the-device.md) (trial).
* Deciders: XOReader project owner
* Date: 2026-12-20

## Context and Problem Statement

[ADR 0001](0001-render-text-with-a-hybrid-glyph-path.md) decides how XOReader turns text into glyphs: a fast character path for most words, and a shaper with glyph tokens for words with font features. It leaves open where the glyph pixels come from. Which glyph source must XOReader use on Xteink-class devices?

Two sources work on the X4 today:

| Source | Used by | How it works |
|---|---|---|
| Pre-rendered bitmaps (`.cpfont`) | CrossPoint | A computer rasterizes the font with FreeType at fixed sizes. The device reads 2-bit bitmaps and metrics from the SD card for each page. |
| Runtime rasterizing | FreeInkBook (stb_truetype), Witch Reader (FreeType and a flash glyph store) | The TTF is in mapped flash or PSRAM. The device rasterizes a glyph the first time it is needed and keeps it in a cache. |

Facts (2026-12-20):

* The X4 has about 30–40 KB of heap free while reading. A runtime glyph miss needs 10.5–14.5 KB of scratch memory, and 22.8 KB for a CFF font (Witch Reader, `memory-allocation-strategy.md` section 9.7).
* Pre-rendered file sizes, 6 sizes (8–18 pt), 4 styles: `ND_Bitter_M` 7.7 MB; `ND_Bitter_M_SC` (with small caps) 9.3 MB; `ND_Bitter_M_CJK` (31,311 glyphs in each style) 128 MB.
* The FreeInkFont interface (`freeink::font::Font`, `RasterFont`) works by Unicode character. A `.cpfont` backend fits it, and so do the glyph tokens of ADR 0001 (U+F0000 + glyph ID).

## Decision Drivers

* Fast: no glyph rasterizing on the device while reading
* Fit the X4 heap without special memory planning for glyph misses
* Storage is cheap
* Faithful rendering: hinting, weight and anti-aliasing thresholds tuned on a computer, where the full FreeType and fontTools are available
* Work with the hybrid glyph path of ADR 0001

## Considered Options

1. Pre-rendered bitmaps (`.cpfont`)
2. Runtime rasterizing with stb_truetype (FreeInkBook today)
3. Runtime rasterizing with FreeType and a flash glyph store (Witch Reader)

## Decision Outcome

Chosen option: **1, pre-rendered bitmaps**, because it does no rasterizing on the device, needs no memory planning for glyph misses, and moves all font tuning to the computer, where it costs nothing at reading time. It also fits the aim "if work can run somewhere else, it runs there".

The `.cpfont` format changes for ADR 0001: it stores glyphs by character **and** by glyph ID (as glyph tokens), with a GSUB/GPOS subset and a trigger table. That format is a follow-up ADR.

### Positive Consequences

* No rasterizing and no FreeType or HarfBuzz on the device. Glyph lookup is a table read.
* Hinting mode, weight, anti-aliasing thresholds and glyph re-centring are chosen and checked on a computer (as in `ND_Bitter_M`).
* Memory use for each page is bounded and known (CrossPoint: up to 512 glyphs for each page).
* Fallback fonts are merged at build time, so the device has one font for each style.

### Negative Consequences

* **Fixed sizes.** Only the built sizes exist (6 sizes now). A finer size control needs more files.
* **A font change needs a rebuild on a computer.** Weight, hinting and anti-aliasing are not reader settings.
* **CJK files are large**: 128 MB for one family in 6 sizes. This is acceptable on an SD card, but it is slow to build and to copy.
* XOReader must add a `.cpfont` backend to FreeInkFont (a `RasterFont` implementation), next to the existing stb_truetype `TtfFont`.
* The X4 Pro and other PSRAM devices could rasterize at runtime, but they get pre-rendered fonts too, for one code path.

### Follow-up decisions

* ADR: the `.cpfont` format for the hybrid glyph path (glyph ID ranges for each source font, `CPac`, trigger table, version).
* ADR: the size set (which sizes, and whether half sizes are needed).
* Possible later: per-book subsets for CJK, if the full CJK files are too slow to copy or to load.

## Pros and Cons of the Options

### 1. Pre-rendered bitmaps (chosen)

* Good, because the device does no rasterizing.
* Good, because font tuning happens on a computer with full tools.
* Good, because CrossPoint proves it on the X4, and its converter (MIT) can be ported.
* Bad, because sizes are fixed, and fonts need a rebuild for every change.
* Bad, because CJK files are large.

### 2. Runtime rasterizing with stb_truetype

* Good, because it supports any size, and FreeInkBook already has it.
* Bad, because a glyph miss costs RAM and CPU while reading. On the X4, the font must also be in mapped flash, because the heap cannot hold a TTF.
* Bad, because stb_truetype has no hinting, so text at small sizes is softer than hinted text.

### 3. FreeType and a flash glyph store

* Good, because it supports any size and setting, and keeps each glyph after its first use.
* Bad, because Witch Reader needed detailed memory planning for glyph misses, and CJK books cannot use its fast in-place build.
* Bad, because it is the most complex option to build and maintain.

## Links

* Refines [ADR 0001: Render text with a hybrid glyph path](0001-render-text-with-a-hybrid-glyph-path.md)
* FreeInk SDK `libs/font/FreeInkFont/include/Font.h` (`Font`, `RasterFont`)
* CrossPoint `fonts/crosspoint-tools/scripts/font-builder/fontconvert_sdcard.py`, `lib/EpdFont/SdCardFont.h`
* Witch Reader `docs/memory-allocation-strategy.md` section 9.7
