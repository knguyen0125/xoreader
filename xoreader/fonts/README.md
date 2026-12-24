# Fonts

This folder builds the reading fonts of XOReader: `.cpfont` files, one for each size, with four styles in each file.

The source fonts are not in git. The builder downloads them once, from fixed versions, and checks each file with its SHA-256. The downloads go to `../out/font-sources`, the built fonts to `../out/fonts`.

## The page

```sh
fonts/page.sh
```

This opens the font builder in the browser: select a family or own font files, look at book pages, build, and save to the SD card or as a ZIP file. The first start installs Vite and compiles the engine for the preview (Docker, about 10 s). The font files stay on the computer.

| Topic | How it works |
|---|---|
| Preview | The pages come from XOReader's engine, so their pixels are the pixels of the X4. It also shows own text or an EPUB file. |
| Advanced | Weight of variable fonts, fit to the pixels, darker edges, even spaces, line height, small caps, figures, fallback fonts for each style, more characters. |
| Save these settings | A `.json` file for the page and for `fonts/build.sh --recipe`. |
| Save to the SD card | Chrome and Edge only. Other browsers download a ZIP file. |

## The command line

It needs Node 24 or newer, and no packages.

```sh
fonts/build.sh                 # every family without CJK, for 14 pt text (about 5 s)
fonts/build.sh XO-Bitter-CJK   # one family; this one downloads about 100 MB and makes 197 MB (about 20 s)
fonts/build.sh --reading 12,14,16,18 XO-Bitter
fonts/build.sh --list
fonts/build.sh --name MyFont --regular a.ttf --bold b.ttf --italic c.ttf --bolditalic d.ttf
```

The last command makes a family from any TTF or OTF files. Only `--regular` is necessary.

## Sizes

A file holds one size, and the X4 cannot resize letters. So a reading size brings all files that its pages need:

| Reading size | Numbers, notes | Headings | Drop cap (Bitter) | XO-Bitter | XO-Bitter-CJK |
|---|---|---|---|---|---|
| 12 | 8, 10 | 14, 18 | 33 | 15 MB | 154 MB |
| 14 | 10, 12 | 16, 20 | 38 | 19 MB | 197 MB |
| 16 | 12, 14 | 18, 22 | 44 | 24 MB | 252 MB |
| 18 | 14, 16 | 20, 24 | 49 | 30 MB | 308 MB |

Build all reading sizes together: files that two sizes share exist once, and only the reading sizes have no mark (flag `0x0008`). See `decisions/0005-choose-font-files-from-the-reading-size.md`.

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
| Monospace letters for code | ASCII from Noto Sans Mono, narrow, at U+EC00 (characters `monospace`) | none: code shows in the text font |
| ff, ffi, ffl | also when the font has no code point for them | only with a code point |
| Sizes | the reading size, and files for its notes, headings and drop caps | 4 to 6: headings use the nearest size |
| Phonetic letters (IPA), technical signs, numbers in circles | in all families | phonetic letters only, as an option of its builder |
| Equal images | stored once: Chinese letters are the same in regular and italic | stored for each style |
| Bitter at 14 pt | 1.8 MB, with CJK 17 MB | 1.4 MB, with CJK 24 MB |

## The Noto Sans in the firmware

`src/flash-extra.ts` adds the letters that CrossPoint's Noto Sans lacks. The sizes are for 12, 14, 16 and 18 pt, measured on 2026-12-24:

| Content | Characters | Flash |
|---|---|---|
| Small capitals and figures, four styles (in use) | 199 | 125 KB |
| Small capitals only | 169 | 106 KB |
| Small capitals only, without the Central European letters | 108 | 71 KB |
| Small capitals only, regular style | 169 | 25 KB |
| Small capitals only, a to z | 26 | 19 KB |

The old-style and fraction figures cost only 18 KB, so they stay. If flash gets short, remove bold italic first: about 31 KB, and small capitals in bold italic are very rare. `XoFlashFont.cpp` must then accept a style without these letters. Not included: Cyrillic small capitals (about 39 KB more), and large capitals for drop caps (about 59 KB more).

## Files

| File | Content |
|---|---|
| `src/core/families.ts` | the sources and the families; a new family needs no other code |
| `src/core/recipe.ts` | what a family is: files, fallback fonts, characters, sizes, options |
| `src/core/build.ts` | builds one size |
| `src/flash-extra.ts` | small capitals and figures for the Noto Sans in the firmware (`src/activities/reader/XoNotoExtra.h`), from the built `XO-NotoSans` |
| `src/core/source.ts` | one font file: its glyph for each character, small caps and figures included |
| `src/core/opentype.ts` | reads the tables: characters, kerning, ligatures, small caps, figures |
| `src/core/sizes.ts` | the files that a reading size needs |
| `src/core/kerning.ts`, `cpfont.ts` | kerning classes, and the file format |
| `src/core/blocks.ts` | the private characters; they must agree with `SmallCapsBlock.h`, `FigureBlock.h` and `MonoBlock.h` of the engine |
| `wasm/` | FreeType and HarfBuzz as WebAssembly: draws the letters, and fixes the weight of a variable font. `wasm/build.sh` needs Docker; its result is in git |
| `src/core/sample.ts`, `zip.ts` | the sample book of the preview, ZIP files |
| `src/cli.ts`, `src/node/` | the command line |
| `index.html`, `src/page/`, `vite.config.ts` | the page. `build.worker.ts` builds, `preview.worker.ts` draws the pages |
| `../sim/web/`, `../scripts/build-web.sh` | the engine for the browser |
| `tests/` | `node --test fonts/tests/` |

`../tests/golden/fonts.sha256` has the SHA-256 of each file of XO-Bitter and XO-NotoSans. `test.sh` builds some of them again and compares.

The FreeType part and the lists of characters come from [crosspoint-tools](https://github.com/crosspoint-reader/crosspoint-tools) (MIT, `LICENSE-crosspoint-tools`).

All source fonts have the SIL Open Font License 1.1: Bitter, Noto Serif, Noto Sans, Noto Sans CJK, Noto Serif CJK, Noto Emoji and LXGW WenKai. A release of built fonts must contain their license notices.
