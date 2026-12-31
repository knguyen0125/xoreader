# File formats of XOReader

XOReader's engine writes its own files. It does not use CrossPoint's `section.bin`, and its `book.bin` is another format with the same name. This document describes the files of the engine. `../docs/file-formats.md` describes CrossPoint's files, which the firmware still uses for its lists, covers and progress.

**All files here are caches.** The device can make each one again from the book and the fonts. So there is no conversion from old versions: a file with another version, other settings or a wrong checksum is ignored and written again. The only format that is made on a computer is `.cpfont`.

## Rules for all files

- Numbers are little-endian. `u16` is an unsigned number of 16 bits, `i16` a signed one. Records have no padding, if the text does not say "as in memory".
- `fnv` is FNV-1a with 32 bits: start 2166136261, factor 16777619.
- **Safe writing:** A file is written as `write.tmp` (or `write2.tmp`) and renamed when it is complete. Images are the exception: they get their name at once, and their size proves that they are complete.
- **Fingerprint of a book:** `fnv` of the last 1,024 bytes of the EPUB file, then XOR with its size. Another file with the same name gives another fingerprint.
- **Generation:** a hash of everything that changes the pages: the page file version, the layout revision, page size, margins, text size, the fonts, the stylesheets, all text settings, and the language (`layoutGenerationHash`).
- **Layout revision:** `kLayoutRevision` in `engine/FreeInkBook/src/cache/PageCache.cpp`. Each change of the layout or of the CSS parser needs a new number. The comment beside it is the history.

## Where the files are

`/.crosspoint/xo/b/<hash>/` is the folder of a book. `<hash>` is `fnv` of the book's path on the card, as 8 hexadecimal digits.

| File | Content | Valid for |
|---|---|---|
| `zip.bin` | List of the files in the EPUB | The book file |
| `book.bin` | Reading order, CSS files, title | The book file and its `zip.bin` |
| `css.bin` | The parsed stylesheets of the book | The book file, one layout revision |
| `<generation>/<chapter>.p` | The pages of a chapter | One generation |
| `<generation>/<chapter>.pb` | The same, from a second layout (when the first file is still read) | One generation |
| `panel.fibp` | The pages of the last note or definition, in the format of `<chapter>.p` | Until the next one |
| `ready.bin` | Which chapters are completely prepared | One generation |
| `gens.bin` | Generations that have pages here | - |
| `select.bin` | What "Select" on a page starts with: magic `XOS1`, `u8` 0 words or 1 notes, two zero bytes, check sum, `u32` the last note that was read (FNV-1a of its file, `#` and its id). `src/activities/reader/XoSelect.h`. No other program makes it again, but a lost file only means: start with words | - |
| `kinds.bin` | The kinds of letters in the book, and the sequence of their backup fonts | - |
| `x0` to `x7` / `<hash>.bin` | A file of the EPUB, unzipped | The book file |
| `x0` to `x7` / `<hash>.idx` | Where the notes of a file start | The book file |
| `i0` to `i7` / `<hash>.lvl` | An image in 4 gray levels, in the size of the page | The book file |
| `fonts.bin` | Font tables and caches of the last layout | The fonts, the build |
| `glyphs.bin` | The letters of the last pages | The fonts, the build |

`/.crosspoint/xo/swap.bin` is one file for all books: the memory of a paused layout.

`/.crosspoint/xo/piece.bin` and `piece0.new` to `piece3.new` belong to the copy of font files that lie in many pieces on the card (`src/activities/reader/XoOnePiece.h`). `piece.bin` has 4 records of 512 bytes: magic `XOP1`, phase (1 copying, 2 comparing, 3 waits for the next start, 4 deleting, 5 not possible), bytes done, size, time, first block of the file and of the copy, path, check sum. Do not change `piece0.new` by hand while its phase is 3 or 4.

The Library has four files in `/.crosspoint/xo/`. The headers in `lib/XoLibrary/` have the exact fields:

| File | Content | Valid for |
|---|---|---|
| `books.bin` | The details of all books, in the sequence of CrossPoint's `library.idx`: the ones in the book, and the ones that show (`XoBooks.h`) | One `library.idx`. A book with the same path, size and time is not read again. |
| `lists.bin` | The sorted rows of the tabs Author, Series and Name (`XoLists.h`) | One `books.bin` and the sort settings |
| `shelf.bin` | 16 bytes for each opened book: path hash, progress in %, check sum (`XoShelf.h`). A record changes in its place and never lies in two sectors, so this file needs no temporary name. | A record: while its sum is correct. |
| `stats.bin` | How long the reader read: totals in the first 512 bytes, then 16 bytes for each book (`XoStats.h`) | Always. **No program can make it again: do not delete it.** |
| `chapter.txt` | The path of the book that was open last, and its chapter, for the first screen | Until the next book |
| `corrections.jsonl` | What the reader changed with "Edit Details": plain text, one JSON object on each line (`XoCorrections.h`) | Always. **No program can make it again: do not delete it.** |

`<chapter>` has at least 4 digits and counts from 0. The digit of `x0` to `x7` is the last hexadecimal digit of the name, modulo 8. The digit of `i0` to `i7` is the hash modulo 8. The names are short on purpose: a search in a folder reads it from its start, and a name of more than 8.3 characters takes more entries. `sim/core/cache_names.h` has the rules.

A text file (`.txt`, `.md`) becomes a small EPUB in the folder of CrossPoint's cache for this file: `text-<size>-<version>.epub`.

## `<chapter>.p`: pages

Version 7 (`kFormatVersion`). The writer does not know the number of pages at the start, so the index and the footer are at the end.

**Header** (12 bytes)

| Field | Type | Notes |
|---|---|---|
| magic | `char[4]` | `FIBP` |
| version | `u16` | 6 |
| reserved | `u16` | 0 |
| generation | `u32` | Must be the present one |

**Page**: one after the other. Other blocks can stand between two pages (below), so use the index to find a page.

| Field | Type | Notes |
|---|---|---|
| firstChar | `u32` | Place of the first character on the page |
| runCount, imageCount, linkCount | `u16` × 3 | Bit 15 of runCount: the page has vertical lines. Its runs have their places on a page that lies on its side: x goes down, y goes to the left. Images and links have the places on the page itself. |
| runs | | See below |
| images | | See below |
| links | | See below |

A *place* counts the characters of the XHTML body with all white space, without `<style>`, `<script>`, `<title>` and `<rp>`. KOReader's XPaths count in the same way.

**Run**: a piece of text with one style, at one position.

| Field | Type | Notes |
|---|---|---|
| x, baselineY | `i16` × 2 | Pixels |
| sizePx | `u16` | Text size in pixels, in the lower 11 bits. 0x1000: one more byte follows the 12 bytes of the run: bits 0-4 the marks beside the letters (`text/Emphasis.h`), bit 5 all letters stand in the space of one. 0x2000: the text goes from right to left; it is in reading order, and its first character stands at the right end. 0x8000: a paragraph starts here, or a line after a `<br>` (a clipping has a new line). 0x4000: the underline or line-through goes on to the next run. |
| style | `u8` | 1 bold, 2 italic, 4 underline, 8 superscript, 16 subscript, 32 monospace (ASCII letters come from U+EC00), 64 line-through, 128 invisible (only its space) |
| letterSpacing | `i8` | 1/4 pixel |
| textBytes | `u16` | |
| place | `u16` | From `firstChar`. 65535: the text is not in the book (a list number, a repeated table header). |
| text | bytes | UTF-8. Small capitals, figures and ligatures are private characters (see `.cpfont`). |
| stepCount | `u8` | |
| steps | (`u8` at, `u8` n) | Before character `at` of the run, the book has `n` more characters. `n` = 0: this character is not in the book. `n` = 251 to 254: the character `at` stands for `n` - 249 characters of the book (a letter that the book stores with separate marks). `n` = 255: the ligature `at` is one character in the book too. |
| shaped word | see below | Only when `letterSpacing` is -128: in place of `text` and `steps`. |
| kernCount | `u16` | 65535: not stored, ask the font |
| kerns | (`u8` skip, `i8` value) | Skip so many characters, then move the pen by value / 16 pixel before the next one |

**Image**

| Field | Type | Notes |
|---|---|---|
| x, y | `i16` × 2 | Top left corner |
| width, height | `u16` × 2 | On the page |
| nameBytes | `u16` | |
| name | bytes | Path in the EPUB. `#xo:rule` is a black box: a table line, a border. The next character is its style: `.` dotted, `-` dashed, `=` double. |

**Link**

| Field | Type | Notes |
|---|---|---|
| x, y | `i16` × 2 | |
| width, height | `u16` × 2 | |
| targetBytes | `u16` | 65535: the same target as the link before, no bytes follow |
| idBytes | `u16` | |
| target, id | bytes | Path in the EPUB ("" is this chapter), and the `id` of the element |

**A shaped word** (Indic scripts, Thai, Khmer, Hebrew with points, Arabic..., `text/Shaped.h`). `len` bytes of glyphs, each: `u16` (bits 0-12 the glyph, which is character U+F0000 + number in the `.cpfont`; bit 13: the advance has one byte; bit 14: no advance follows; bit 15: an offset follows), `u8` or `u16` advance in 1/16 px, `i8` to the right and `i8` down in px. Behind them the text of the book: `u8` characters, `u8` bytes, UTF-8. The count of `kerns` is 0.

**Blocks between the pages.** A chapter with many pages or many `id`s does not fit in the memory of the writer. Then parts of the index and of the anchor table go into the file early. A reader needs only the anchor blocks: `u32` offset of the block before (0: none), `u32` 0, then pairs (`u32` hash of the id, `u32` place).

**Index**: for each page `u32` offset, `u32` charStart. `charStart` is the end of the text on the pages before.

**Anchor table**: pairs (`u32` `fnv` of the id, `u32` place). If the first hash is 4294967295, its second number is the offset of the last anchor block.

**Footer** (32 bytes): `u32` indexOffset, pageCount, anchorOffset, anchorCount, totalChars, the kinds of letters in the pages (one bit for each, `text/LetterKinds.h`), a number of the backup fonts of these kinds (`CpFamily::kindsPrint`), then `FIBX`. With another number, the file is old.

**Partial file** (40 bytes at the end): the same seven numbers, `u32` bytes of the chapter read so far, `u32` bytes of the chapter, then `FIBx` with a small x. The chapter is not complete, but its pages can be read.

## `zip.bin`

| Field | Type | Notes |
|---|---|---|
| magic | `char[4]` | `XOZI` |
| version, fingerprint, count | `u32` × 3 | Version 1 |
| files | (`u32`, `u32`) × count | `fnv` of the name, offset of its record in the ZIP directory. Sorted. |
| steps | `u32` for each 64 files | The hash of the files 0, 64, 128... Only this part stays in memory. |

## `book.bin`

| Field | Type | Notes |
|---|---|---|
| magic | `char[4]` | `XOBI` |
| version, fingerprint | `u32` × 2 | Version 1 |
| zipSum | `u32` | Checksum of `zip.bin` |
| files, chapters, cssFiles, textBytes | `u32` × 4 | |
| chapters | `u32` each | `fnv` of the name, in reading order |
| cssFiles | `u32` each | |
| steps | `u32` for each 64 files | The same as in `zip.bin` |
| title, author, language | text | UTF-8, each ends with a zero byte |
| checksum | `u32` | `fnv` of everything before |

## `css.bin`

The parsed CSS files of the book, as in the memory of the device. The header has 13 × 4 bytes:

`XOCS`, layout revision, fingerprint, memory limit for the stylesheet, sizes of the two records (`CssRule` × 65536 + `CssCompound`), content hash, then the numbers of rules, compounds, refs, declaration bytes, bytes of the reader's stylesheet, CSS files, and `fnv` of the data.

The data: rules, compounds (each different one once), refs (`u16` numbers of compounds, a selector is a list of them), and packed declarations. A packed declaration is a count, then pairs (position of a byte in `CssDecl`, value) for the bytes that are not the default.

## `ready.bin` and `gens.bin`

- `ready.bin`: `u32` generation, `u32` number of the backup fonts of the book, then one bit for each chapter, the lowest bit first. 1: text and images are ready.
- `gens.bin`: up to 32 generations as `u32`, the present one first. The pages of the others are deleted in the background.
- `kinds.bin`: `u32` layout revision, `u32` one bit for each kind (`text/LetterKinds.h`), then 20 bytes: the kinds whose font was asked for, in this sequence, and `u8` their number. The fonts load in this sequence when the book opens.

## Unzipped files and note indexes

- `<hash>.bin` is the file as it is in the EPUB. The hash comes from its name, its place, its sizes, and the size of the book. It is complete when its size is the unzipped size.
- `<hash>.idx`: `XONI`, `u32` version (1), `u32` size of the unzipped file, then pairs (`u32` `fnv` of the id, `u32` offset of the start tag of the note) in the sequence of the document.

## `<hash>.lvl`: images

No header. The rows from top to bottom, each with (width + 3) / 4 bytes. A pixel has 2 bits, the first pixel in the highest bits: 0 white, 1 light gray, 2 dark gray, 3 black. Width and height are in the page file, and they are part of the name. The file is complete when its size is right.

## `fonts.bin` and `glyphs.bin`

These are copies of memory, for a faster start. They depend on the build of the firmware, so no other program should read them.

Both start with 96 bytes: magic (`XOFC` or `XOPG`), version (4), fingerprint of the fonts, four sizes that must be equal to those of the firmware, a count, and 64 bytes that say which text size of which font has which number (255: the number is free). The keys behind them use these numbers.

## `swap.bin`

The memory of the paused layout, without a header: first the block of the layout, then the used part of the work block. It is valid only until the layout goes on, and never after a restart.

## `.cpfont`: fonts

Version 4, the format of CrossPoint. One file has one size and up to 4 styles. The file name ends in `_<size in pt>.cpfont`. The font builder (`fonts/`) writes it.

**Header** (32 bytes): `CPFONT` and two zero bytes, `u16` version (4), `u16` flags, `u8` number of styles, zeros.

| Flag | Meaning |
|---|---|
| 1 | The images have 4 levels |
| 2 | Has small capitals |
| 4 | Has old-style and fraction figures (XOReader) |
| 8 | A size for notes, headings or drop caps, not for the text (XOReader) |

**Style** (32 bytes each)

| At | Type | Notes |
|---|---|---|
| 0 | `u8` | 0 regular, 1 bold, 2 italic, 3 bold italic |
| 4, 8 | `u32` × 2 | Number of ranges, number of glyphs |
| 12 | `u8` | Line height |
| 13, 15 | `i16` × 2 | Ascender, descender |
| 17, 19 | `u16` × 2 | Letters with a left and a right kerning class |
| 21, 22 | `u8` × 2 | Number of left and right classes |
| 23 | `u8` | Number of ligatures |
| 24 | `u32` | Where the tables of the style start |
| 28 | `u32` | Where the shaping section starts, 0: none: `CPSH`, `u16` version (2), `u16` 0, `u32` pixels of an em × 64, `u32` bytes, `u32` hash (FNV-1a, last bit set), then a small OpenType font with the layout tables (Indic scripts, ADR 0006) |

**Tables of a style**, one after the other:

1. Ranges: `u32` first character, `u32` last, `u32` index of the first glyph.
2. Glyphs, 16 bytes: `u8` width, `u8` height, `u16` advance in 1/16 pixel, `i16` left, `i16` top above the baseline, `u16` bytes of the image, `u16` 0, `u32` offset of the image from the first image of the style.
3. Kerning classes: (`u16` character, `u8` class), first left, then right. Then a table of left × right values, `i8` in 1/16 pixel.
4. Ligatures: `u32` left × 65536 + right, `u32` the character for both.
5. Images: 2 bits for a pixel, 3 is full ink. The rows follow each other without a gap. Equal images are stored once (XOReader), so an image can be in the part of a later style.

**Private characters** stand for forms that have no character of their own:

| Characters | Form |
|---|---|
| U+E800 and following | Small capitals, in the sequence of `SmallCapsBlock.h` |
| U+EB00-U+EB09 | Old-style figures 0 to 9 |
| U+F0000 and following | Glyph 0, 1, 2... of the shaping section |
| U+EB10-U+EB19, U+EB20-U+EB29 | Figures above and below a fraction line |
| U+EC00-U+EC5E | Monospace letters for ASCII 0x20-0x7E (`MonoBlock.h`). A page file has the ASCII letter and the style 32. |

They occur in page files and fonts, never in a clipping or a search: `Reader::plainText` changes them back.

## TTF and OTF fonts: `/.crosspoint/xo/ttf/<folder>/`

A family of TTF or OTF files (ADR 0010, `engine/ttf`). `<folder>` is the hash of the path of the font folder. The X4 can make all these files again. All numbers are little-endian.

| File | Content |
|---|---|
| `index.bin` | A font with a fixed weight: its index. A variable font: only the header, with the weights that it has |
| `w<text>_<bold>_index.bin` | A variable font: the index for these two weights |
| `<pt>.bin`, `w<text>_<bold>_<pt>.bin` | The letters of one size that a page needed so far |

**`trying`** exists only while the X4 makes an index: `u32` hash of the names, sizes and times of the font files, `u32` how often the work started and never ended. With 2, the font is not tried again.

**Index.** The header has one sector: `XOTI`, `u32` version, `u32` hash of the names, sizes and times of the font files, `u32` bytes, the weights, the units of an em for each font file, a part for each style (`StyleHead` in `TtfFamily.h`), and a check sum. Then for each style:

1. Letters: `u16` glyph, `u16` width in font units, in the sequence of the characters.
2. Ranges of characters, as in a `.cpfont`, and one byte for each: from which font file (bits 0-3), or a capital in the size of a small capital (bit 7), or glyphs of the shaper, which get no made italic (bit 6). The glyphs of the shaper are the last range: U+F0000 and following, one for each glyph of the font, only for a font with letters of a script that needs shaping. Then one bit for each 64 letters: all of them are 1 em wide, so a layout does not read their widths.
3. For such a font: a small OpenType font for the shaper, as behind `CPSH` in a `.cpfont`. It has copies of `GDEF`, `GPOS`, `GSUB`, `cmap`, `head`, `hhea` and `maxp`, and `hmtx` with the widths at the weight. `CPac` has the filters of the lookups (`docs/file-formats.md`). `XOvr` is only for a variable font: `u16` version (1), `u16` number of regions in the variation store of `GDEF`, and for each region how much of it is in effect at the weight (`i32`, 16.16, big-endian).
4. For a font with other forms of Chinese characters (`locl`, `vert`): ten places (`u32`, 0: none), at `formsAt`. First the forms of Japan, Korea, the mainland, Taiwan and Hong Kong, then their forms for vertical lines. The glyphs of all forms are letters of the index from `formsFirst` on, each once.
   - Bit 31 of a place is set: a list with one `u16` for each letter from `formsFrom` on. It is the number of the form from `formsFirst` on, 0xFFFF: none.
   - Else a table from glyph to glyph: 1,024 parts of 10 bytes (`u16` forms before this part, a bit for each of its 64 glyphs), then the numbers of the forms (`u16`).
5. Ligatures and kerning classes, as in a `.cpfont`. The kerning values are `i16` in font units.

The letters for code (U+EC00 and following) come from a further source, `NotoSansMono.ttf` of the firmware.

**Letters of a size.** A header sector (`XOTI`, version, hash of font and weight, end of the lists). Then for each style a list of `u16`: the sector with the records of 32 letters each, 0: none. A record has 16 bytes: `u8` width, `u8` height, `u16` bytes, `i16` left, `i16` top (plus 2048 for each 1/16 px that the ink lies to the right of its true place), `u32` place of the image, `u16` width of the letter in font units, `u16` check sum. The images follow, 2 bits for a pixel, as in a `.cpfont`. An image is written before its record, and a record whose image is behind the end of the file does not count. So a loss of power costs only the last letters.

## Backup fonts: `/.crosspoint/xo/`

| File | Content |
|---|---|
| `/.crosspoint/xo-script-fonts.txt` | The choice of the reader, one line for each kind: `khmer=NotoSerifKhmer`. A kind without a line is automatic. **Not a cache: the X4 cannot make it again.** |
| `/.crosspoint/xo-font-weights.txt` | The weights of each reading font: `Bitter Variable=500,700`. The font of the firmware is `(built-in)`. **Not a cache.** |
| `fontlist.bin` | The font families of the last start (`lib/EpdFont/XoFontList.h`): `u32` "XOFL", `u32` version (1), `u32` a number of all names in the font folders, `u32` number of families, `u32` check sum. For each family: `u8` bit 0 visible folder, bit 1 files without a folder; `u8` length, the name. Another set of names, or a wrong check sum: the X4 looks into each folder and writes it again. |
| `covers.bin` | `u32` version (2), `u32` number of families. For each: `u32` hash of its folder, `u32` bytes of the font file that was looked at, `u32` the kinds that it has. |

## Word list

`<language>.words` in `/fonts/words` (or `/.fonts/words`), for all fonts of the script, or in the folder of a font family, for this one: `thai`, `lao`, `khmer` or `myanmar`. `tools/words.py` writes it from a list of ICU.

| At | Type | Notes |
|---|---|---|
| 0 | `XOWL` | |
| 4 | `u16` | Version (1) |
| 6 | `u8` | Script: 10 Thai, 11 Lao, 12 Khmer, 13 Myanmar |
| 7 | `u8` | Number of parts of 128 KB (the last one is shorter) |
| 8 | `u32` | Bytes of the tree |
| 12 | `u32` | Letters of the longest word |
| 16 | `u32` for each part | Hash (FNV-1a, last bit set) |
| 64 | the tree | `u16` units, the first node at 0 |

A node is a list of edges. An edge is one unit:

| Bits | Meaning |
|---|---|
| 0-6 | The letter, from the first character of the script |
| 7 | The last edge of the node |
| 8 | A word ends with this letter |
| 9 | The next node follows this edge directly |
| 10 | There is no next node |
| 11-15 | Without bits 9 and 10: the high bits of the place of the next node. The next unit has the low 16 bits |

## When a format changes

1. Change the version of the file (`kFormatVersion`, `kVersion`, `kCachesVersion` and others), or `kLayoutRevision` when only the content is different.
2. Change this document in the same commit.
3. Run `test.sh`. The change makes all prepared books invalid, so collect several changes for one firmware.
