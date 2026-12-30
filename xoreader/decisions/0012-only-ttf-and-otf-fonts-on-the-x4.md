# Only TTF and OTF fonts on the X4

* Status: accepted (Human, 2026-12-30)
* Changes: [ADR 0002](0002-use-pre-rendered-bitmap-fonts.md), [ADR 0010](0010-draw-ttf-fonts-on-the-device.md)

## Context and Problem Statement

The X4 had two kinds of fonts: `.cpfont` files, which a computer makes, and TTF or OTF files. Since 2026-12-30 both give the same pages for all scripts. Does the X4 still need both?

## Decision Outcome

The firmware reads only TTF and OTF fonts. The flag `XO_CPFONT` in `platformio.ini` (0) turns `.cpfont` files on again.

* **Out with the flag:** `.cpfont` families on the card, "Manage Fonts" (it downloads such families), and the setting for the menu font. `lib/EpdFont/SdCardFontOff.h` has empty classes in place of CrossPoint's readers, so its other files stay as they are.
* **Not changed:** the engine. A size of a TTF font looks like a `.cpfont` file for it, and the tests on the computer compare both kinds.
* **Word lists** for Thai, Lao, Khmer and Myanmar are for all fonts of the script: `/fonts/words/khmer.words`. A list next to a font goes before it.
* **Fonts and word lists to download** come later from a pre-release on GitHub (`scripts/build-font-release.py` makes its content). The X4 looks for firmware only in `releases/latest`, which never is a pre-release.

### Positive Consequences

* 55 KB more free flash. One kind of font for the reader.
* A family takes 0.1 to 3 MB on the card (Chinese 33 to 52 MB), not 66 MB (Chinese 664 MB).

### Negative Consequences

* A card with only `.cpfont` families shows Noto Sans until it has TTF files.
* Until the download exists, a reader copies the files, or sends them with the web page of the X4 (File Transfer, Fonts).
* Not supported: variable OTF fonts (`CFF2`) and font collections (`.ttc`). The X4 says "Cannot load the font", and takes Noto Sans.
