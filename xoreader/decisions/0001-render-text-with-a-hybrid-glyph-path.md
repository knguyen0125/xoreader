# Render text with a hybrid glyph path

* Status: superseded by [ADR 0004](0004-build-fonts-with-one-typescript-program.md) (2026-12-22): the `.cpfont` format stays, without a shaper on the X4. The measurements and the comparison of the options stay valid.
* Deciders: XOReader project owner
* Date: 2026-12-20

## Context and Problem Statement

XOReader must apply a font's OpenType features faithfully (aim "Correct") and keep reading fast on the Xteink X4 (aim "Fast"). How must the firmware store fonts and turn text into glyphs, so that both aims hold on an ESP32-C3 without PSRAM?

### The device

- ESP32-C3: one core at 160 MHz, about 400 KB SRAM, no PSRAM. About 30–40 KB of heap is free while reading (measured on the X3 by Witch Reader, 2026-09).
- 16 MB flash and an SD card. Storage is cheap. RAM and CPU are not.
- FreeType and HarfBuzz cannot run at runtime on every glyph: HarfBuzz needs about 0.5–1 MB of code and allocates heap for each call (estimate, not measured on this device).

### The starting point: CrossPoint's `.cpfont`

CrossPoint uses a pre-rendered bitmap font. A computer rasterizes the font with FreeType at fixed sizes and writes 2-bit bitmaps to a `.cpfont` file. The firmware reads only bitmaps and metrics from the SD card.

The file stores glyphs **by Unicode character**. This key causes most of the gaps:

| Feature | Result of keying by character (CrossPoint, 2026-12) |
|---|---|
| Small caps (`smcp`) | No character exists, so the firmware scales the capital bitmap to 3/4. A branch adds a Private Use block (U+E800 + index) as a workaround. |
| Ligatures (`liga`) | Only ligatures with a Unicode character (U+FB01 for fi). Bitter keeps 2 of its 5. |
| `onum`, `tnum`, `frac`, `sups`, `ordn`, `dlig`, `calt`, `locl`, `ccmp` | Not supported |
| Kerning | Character pairs. For `.cpfont` fonts, layout measures words **without** kerning and draws them **with** kerning. The mean difference is 0.79 px per word, and up to 10.7 px for an all-capital word (Bitter Medium, 14 pt). |

CrossPoint already contains half of a glyph-indexed design, for Indic scripts (PR #3787, 2026-11-19):

- `.cpfont` files that shape store the bitmap of glyph ID *g* at the "character" U+F0000 + *g* (`ShapingTokens.h`).
- `OtShaper` applies GSUB and GPOS from a `CPac` section in the font.
- `section.bin` stores the shaped result of a word as tokens in `display[]`. The renderer draws the tokens if they exist, and the plain text otherwise.

### Measurements (2026-12-20)

Corpus: Book H, a Standard Ebooks-style build, 170,634 words. Font: Bitter Medium.

| Reason a word needs a font feature | Share of words |
|---|---|
| Inside a small-caps element (`h1`–`h6`, `hgroup`, `b`, `strong`) | 0.19 % |
| Contains a digit (`onum`, which Standard Ebooks CSS asks for) | 0.03 % |
| Matches one of Bitter's 66 `calt` context rules | 0.81 % |
| **Total, with ligatures on a pair table** | **about 1 %** |
| Ligature pair ff, fi, fl | 1.41 % |

Storage: Bitter Medium has 1,486 glyphs, and 508 have no Unicode character (254 small caps, 65 case forms, 30 number forms and others). At 14 pt this adds about 44 KB to each style, or +12 % to the file.

## Decision Drivers

* Correct: apply the font's features as the font designer intended
* Fast: no extra work on the page turn, and little extra work on the chapter build
* Must fit the X4 heap (about 30–40 KB free while reading)
* Storage is cheap; RAM and CPU are not
* Build on the FreeInk SDK (FreeInkFont, FreeInkBook), and port proven parts from CrossPoint (MIT)
* Do the expensive work on a computer when possible

## Considered Options

1. **Status quo**: bitmaps by character, plus a workaround for each feature (a Private Use block for small caps, Unicode ligature characters)
2. **Glyph-indexed, shape every word**: bitmaps by glyph ID, and the shaper runs on every word
3. **Hybrid glyph path**: bitmaps by character and by glyph ID; a cheap character path for most words, and the shaper only for words that need a feature
4. **Outlines and a device glyph cache**: TTF in flash, rasterize each glyph on the device at first use, keep the bitmap in a flash log (Witch Reader `FlashGlyphStore`)
5. **Full runtime engine**: FreeType and HarfBuzz on the device (KOReader, Kobalt)

## Decision Outcome

Chosen option: **3, hybrid glyph path**, because it is the only option that applies all GSUB and GPOS features, fits the X4 heap, and keeps the cost of about 99 % of words the same as today.

### The design

```
BUILD TIME (computer, converter)
  font ─┬─ characters → 2-bit bitmaps                          ← fast path
        ├─ glyphs without a character → bitmaps at U+F0000 + id ← shaped path
        ├─ GSUB/GPOS subset for the supported features (CPac)
        └─ trigger table: every (character, next character) pair, or single
           character, that starts a default-on rule (liga, calt, ccmp, locl)

LAYOUT TIME (device, each word)
  CSS feature active on this run (smcp, onum, …)?   ── yes ─┐
        │ no                                                │
  any pair of the word in the trigger table?        ── yes ─┤
        │ no (about 99 %)                                   ▼
  FAST PATH                                     SHAPED PATH (about 1 %)
  advances + pair kerning (in the               OtShaper with the default
  measurement and in the drawing)               features + the CSS features
        │                                       → glyph tokens in display[]
        └───────────────── section.bin ─────────────────────┘

DRAW TIME (device, each page)
  word has display[] ? draw its tokens : draw its text
```

### Rules

1. **The trigger table is complete by construction.** The converter computes it from the font: the first glyph of every ligature, and the input glyph and context of every default-on context rule. For a word with no trigger and no CSS feature, the fast path gives the same glyphs and positions as the shaper.
2. **Check pairs, not single characters.** A single-character test would send every word with "f" to the shaper, because Bitter has `calt` rules on f.
3. **`locl` depends on the book language.** Load the triggers of the book's language when the book opens.
4. **Shape within one source font.** A `.cpfont` merges glyphs from several source fonts. Split a word into runs by source font before shaping, and store glyph IDs for each source font.
5. **Reshape after a hyphenation split.** A split can break a ligature or a context ("ff" at a break point). Shape both parts of a split word again.
6. **Kerning is the same in layout and drawing.** The fast path measures with pair kerning, as it draws.

### Feature set, version 1

| Feature | Default | How it is turned on |
|---|---|---|
| `kern`, `liga`, `calt`, `ccmp` | On | Always |
| `locl` | On | Book language |
| `smcp`, `c2sc` | Off | CSS `font-variant(-caps)` |
| `onum`, `lnum`, `tnum`, `pnum`, `frac`, `ordn`, `zero` | Off | CSS `font-variant-numeric` |
| `sups`, `subs` | Off | CSS `font-variant-position` |
| `dlig` | Off | CSS `font-variant-ligatures` |

`ss01`–`ss20`, `case` and `font-feature-settings` are out of scope for version 1.

### Positive Consequences

* All GSUB and GPOS features of the supported set work, with the glyphs that the font designer drew.
* Small caps, ligatures and kerning use one mechanism. The Private Use small-caps block and the ligature pair table can be removed.
* Layout and drawing use the same kerning, so justified lines end at the margin.
* The page turn does not change: it draws stored glyphs or stored tokens.
* Most parts exist and can be ported: CrossPoint (MIT) has the converter, `OtShaper`, the `CPac` section, the glyph tokens and `display[]`. FreeInkFont has FreeType, stb_truetype and GSUB/GPOS readers. FreeInkBook's page records can carry the shaped glyphs, as its ligatures already do.

### Negative Consequences

* A new `.cpfont` version. Every font must be built again, and `section.bin` needs a new version.
* The converter becomes more complex: glyph closure over GSUB, trigger tables, glyph IDs for each source font.
* Chapter builds are slower for the words that take the shaped path. The cost on the X4 is not measured.
* Fonts with many context rules (script fonts) send many words to the shaper. The result stays correct, but the build is slower.
* Fixed sizes stay: the fonts are still pre-rendered at 6 sizes.
* A context rule that crosses a space is not applied, because each word is shaped alone. Bitter has no such rule. Book fonts rarely have one.

### Follow-up decisions

* ADR: book engine, extend FreeInkBook or write a new one. This ADR fits both: it decides the font path, not the engine.
* Glyph source behind the hybrid path: decided in [ADR 0002](0002-use-pre-rendered-bitmap-fonts.md), pre-rendered bitmaps (`.cpfont`).
* ADR: the `.cpfont` version that this design needs (sections, glyph ID ranges for each source font, the trigger table).
* ADR: how CSS turns features on (`font-variant-*`, and reader settings as a cascade origin).

### Validation

* **Equivalence test (fitness function, in CI):** for a word corpus and each supported font, the fast path and the shaper (and HarfBuzz as a reference) must give the same glyph IDs and the same advances for every word that the trigger table sends to the fast path.
* **Share of shaped words:** measure it on a corpus of real books for each bundled font. Expected: about 1 % for Bitter in English prose.
* **Device benchmark:** chapter build time and peak heap on the X4, before and after. Set a limit before the implementation starts.
* **Storage:** size of each font file, before and after. Expected: about +12 % for Bitter.
* After-action review one month after the first implementation: compare the measurements with this ADR.

## Pros and Cons of the Options

### 1. Status quo

* Good, because no change is needed and it is the cheapest at runtime.
* Bad, because each feature needs its own workaround and its own Private Use range.
* Bad, because glyphs without a Unicode character cannot be stored (`dlig`, `calt`, alternates).
* Bad, because kerning is different in layout and drawing.

### 2. Glyph-indexed, shape every word

* Good, because it is simple and correct: one path for all words.
* Bad, because the shaper runs on every word, which makes every chapter build slower on a 160 MHz core, to change about 1 % of the words.

### 3. Hybrid glyph path (chosen)

* Good, because it is correct for all supported features and costs nothing extra for about 99 % of words.
* Good, because it can port CrossPoint's token mechanism, `OtShaper` and `display[]`, which already work on the X4.
* Bad, because two paths must stay equivalent. The trigger table and the equivalence test are necessary, not optional.
* Bad, because the converter and the font format become more complex.

### 4. Outlines and a device glyph cache

* Good, because any size, weight and hinting setting works without a rebuild.
* Bad, because a glyph miss needs 10.5–14.5 KB of scratch memory (22.8 KB for a CFF font) on the X4 (Witch Reader, section 9.7).
* Bad, because the first page with new glyphs is slower, and CJK books cannot use the fast in-place build.
* Bad, because it still needs a shaper for features. It solves sizes, not features.

### 5. Full runtime engine

* Good, because it is the most faithful (HarfBuzz) and the most flexible.
* Bad, because it does not fit the X4. It needs PSRAM.
* Possible later for a PSRAM-only device, as a separate ADR.

## Links

* Research: CrossPoint: Standard Ebooks compatibility and small caps (private page)
* Research: From book file to e-ink pixels (private page) (Step 5: font features)
* CrossPoint `lib/EpdFont/ShapingTokens.h`, `lib/OtShaper`, `fonts/crosspoint-tools/scripts/font-builder/fontconvert_sdcard.py`
* Witch Reader `docs/memory-allocation-strategy.md` section 9.7, `docs/file-formats.md` ("The TTF glyph store")
