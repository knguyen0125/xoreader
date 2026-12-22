# Fonts

This folder builds the reading fonts of XOReader: `.cpfont` files, one for each size, with four styles in each file.

Only scripts are in git. `build.sh` downloads the source fonts once, from fixed versions, and checks each file with its SHA-256. The downloads go to `../out/font-sources`, the built fonts to `../out/fonts`.

## Build

```sh
fonts/build.sh                 # every family without CJK (about 40 s)
fonts/build.sh XO-Bitter-CJK   # one family; this one downloads about 100 MB and makes 556 MB
fonts/build.sh --list
fonts/build.sh --name MyFont --regular a.ttf --bold b.ttf --italic c.ttf --bolditalic d.ttf
```

The last command makes a family from any TTF or OTF files. Only `--regular` is necessary. `--darken` and `--recentre` are what XO-Bitter uses: darker edges of the letters, and even spaces after the hinting.

## Install

1. Copy the folder `out/fonts/<family>` to `/fonts` on the SD card.
2. On the X4, select the family in Settings, Reader, Text Settings.

Note: The X4 reads a font file faster when it is in one piece on the card. For large families, delete the old folder first, then copy the new one.

## What makes these files different from CrossPoint's

The file format is the same (`.cpfont` version 4), so XOReader also reads the fonts that CrossPoint offers in Manage Fonts. A family from this folder has more glyphs and more sizes:

| Item | XOReader | CrossPoint |
|---|---|---|
| Small caps | the font's own small caps, or scaled capitals, at U+E800 | none: XOReader then shows capitals |
| Old-style and fraction figures | at U+EB00 | none: the normal figures show |
| ff, ffi, ffl | also when the font has no code point for them | only with a code point |
| Sizes | 12, from 6 to 27 pt (headings, notes and drop caps use them) | 4 to 6: headings use the nearest size |
| Bitter at 14 pt | 1.6 MB, with CJK 34 MB | 1.4 MB, with CJK 24 MB (the same font from CrossPoint's converter alone) |

## Files

| File | Content |
|---|---|
| `families.toml` | the sources and the families; a new family needs no code |
| `build.py`, `build.sh` | the build |
| `small_caps.py`, `figures.py` | add the glyph blocks; they must agree with `SmallCapsBlock.h` and `FigureBlock.h` in `engine/FreeInkBook/include/text` |
| `recentre.py` | puts hinted letters back to their place |
| `converter/` | the `.cpfont` converter of [crosspoint-tools](https://github.com/crosspoint-reader/crosspoint-tools) (MIT, commit `a7ae0fa`), unchanged |

All source fonts have the SIL Open Font License 1.1: Bitter, Noto Serif, Noto Sans, Noto Emoji and LXGW WenKai. A release of built fonts must contain their license notices.
