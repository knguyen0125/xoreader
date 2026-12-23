# Build fonts with one TypeScript program, and keep the `.cpfont` format

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-22

## Context and Problem Statement

XOReader reads pre-rendered `.cpfont` files ([ADR 0002](0002-use-pre-rendered-bitmap-fonts.md)). Until now, CrossPoint's converter in Python made them, and three Python scripts of XOReader changed its behavior while it ran: small caps, figures and spacing. The builder must become easy to use (a page with a preview), and the files must become smaller (556 MB with Chinese, Japanese and Korean). [ADR 0001](0001-render-text-with-a-hybrid-glyph-path.md) also planned a new font format. How must XOReader build its fonts, and in which format?

## Decision Drivers

* Easy to use: select a font, see book pages, get the files
* The preview must show the pixels of the X4
* The letters of XO-Bitter must not change
* Fonts from CrossPoint must continue to work
* One implementation, not two that must agree

## Considered Options

1. **Keep Python**, with a fourth script for shared images, and a local server for a page
2. **One TypeScript program**: FreeType and HarfBuzz as WebAssembly, for a page and for the command line
3. **Use CrossPoint's page** and send the missing options to that project
4. **A new font format** with glyphs by number and a text shaper on the X4 (ADR 0001)

## Decision Outcome

Chosen option: **2, one TypeScript program, and the format stays `.cpfont` version 4.**

* The core (`fonts/src/core`) runs in a browser and in Node. The page and the command line give the same bytes.
* FreeType is the version of the Python build (2.13.2), with HarfBuzz and with the curve method of 64-bit computers. With these, the output for XO-Bitter was byte for byte the output of Python (6, 14 and 27 pt), after the mistake below was built in for the comparison.
* The preview is XOReader's engine as WebAssembly (`sim/web`). Its pages are the pages of the X4.
* Equal images are stored once in a file. The image is stored with the last style that uses it, because an offset cannot be negative. Readers of version 4 accept this.
* Small caps, figures and ligatures stay at private characters. Option 4 would add context rules (0.8 % of the words in the test book of ADR 0001) and rare features, but it needs a shaper on the X4, new page files and a second format.

### Positive Consequences

* XO-Bitter-CJK: 266 MB in place of 556 MB, built in about 20 s in place of several minutes. A family without CJK: about 5 s.
* The comparison found a mistake of the Python build: in italic and bold italic, "ff", old-style and fraction figures were 17 % too small. The size of the last small cap stayed active.
* No Python for fonts, and no packages for the command line. The page needs Vite and TypeScript.

### Negative Consequences

* The WebAssembly module (2.6 MB) is in git. A change of it needs Docker or Emscripten.
* The reader for OpenType tables is XOReader's own. It reads what the builder needs: characters, pair kerning, single substitutions and ligatures.
* Context rules (`calt`), language forms (`locl`) and discretionary ligatures stay without support.

### Validation

* `tests/golden/fonts.sha256` has the SHA-256 of each file of XO-Bitter and XO-NotoSans. `test.sh` builds six of them again.
* `node --test fonts/tests/` tests the parts of the core.

## Links

* Changes [ADR 0001](0001-render-text-with-a-hybrid-glyph-path.md): no new format and no shaper on the X4
* FreeType part and lists of characters from [crosspoint-tools](https://github.com/crosspoint-reader/crosspoint-tools) (MIT)
* Changed by [ADR 0006](0006-shape-indic-scripts-on-the-device.md): a shaper on the X4 for Indic scripts only
