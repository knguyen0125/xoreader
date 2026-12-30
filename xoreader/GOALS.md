# Goals

## The purpose: the reader forgets the device

Good software stays out of the way. The joy of reading is the next page, not yet turned, and the reader is impatient to see it. Our duty is that the reader has a good time in the book and does not notice the firmware (project owner, 2026-12-24).

Two things break the immersion:

| What breaks it | Examples | Goals against it |
|---|---|---|
| **Friction** | A wait while the book is indexed, a slow page turn, a press that seems lost | 2 |
| **Surprises** | A page that looks completely different from the book: small capitals that are missing, a subtitle in the wrong place, an additional empty line in a verse (`span + br`). A lost word. A wrong bookmark. | 1, 3 |

One question decides in doubt: **does the reader notice it?** Remove what the reader notices. Do not spend the reader's time or battery on what nobody notices.

XOReader has four goals for this. They decide what is built, what is tested, and which of two solutions is better.

| # | Goal | In one sentence |
|---|---|---|
| 1 | **Faithful** | A page looks as the book's author and designer made it. |
| 2 | **Delightful** | The device feels like a powerful e-reader: page turns are snappy, chapter changes are seamless. |
| 3 | **No surprises** | No text is lost, and every function works on every word. |
| 4 | **Customizable** | The defaults show the book faithfully, and readers can tune it to their taste. |

**The test for a page: does KOReader lay it out the same way?** XOReader is meant to be KOReader for XTEInk-class devices: that is where its name comes from (project owner, 2026-12-24). KOReader decides in doubt how a page must look. A difference needs a reason, for example the small screen, and the reason stands in [CSS-SUPPORT.md](CSS-SUPPORT.md). Typography must work in each language, not only in English: small capitals need their Vietnamese letters too.

**The distant goal: share it.** Other people must be able to install XOReader and have the same joy. So nothing may depend on one person's books, fonts or settings, the defaults must be right for a first book, and [the rule for the worst case](#3-no-surprises) applies to books that we never saw.

**Why XOReader exists.** CrossPoint 2.1.0 is a good and fast reader. XOReader exists for two reasons:

- **Faithful pages (goal 1).** Books must look as they were made, and that needed another engine.
- **Speed (goal 2).** It was a reason from the start, and it still is. CrossPoint 2.1.0 made much progress in speed, so this reason weighs less now than it did (project owner, 2026-12-24).

CrossPoint 2.1.0 is the lowest level of speed: XOReader must not be slower. More speed is welcome where a reader feels it, above all where a wait goes away.

Each goal below has its meaning, the work that makes it possible (the enablers), the way to check it, and the known gaps. The numbers were measured on the Xteink X4 (160 MHz, about 250 KB of heap), if the text does not say something else. `../CLAUDE.md` has all measurements. [FEATURES.md](FEATURES.md) compares the result with CrossPoint, for people who choose a firmware.

## 1. Faithful: the book as it was made

**Meaning.** XOReader follows the CSS of EPUB 3 books for text and pages. [CSS-SUPPORT.md](CSS-SUPPORT.md) lists every property. If a small page cannot show what the CSS asks for, the text stays readable and complete.

| Enabler | What it gives |
|---|---|
| Own book engine (FreeInkBook, reworked) | Real selectors and the cascade: built-in, reader, book. `!important`, `:not()`, `:has()`, attribute selectors, `::first-letter`, `::before`, `::after`. |
| Layout of CSS 2.1 for text and pages | Page breaks, orphans and widows, floats, tables with borders and spans, lists, code blocks, borders, small images in a line of text. |
| TTF and OTF fonts on the device | Real small caps, old-style and fraction figures, ligatures (ff, ffi, ffl), kerning, and the shaping of 16 scripts. The X4 draws each letter once and keeps it on the card. |
| Font builder | Was the way to all fonts until 2026-12-29. It still makes `.cpfont` files for a firmware with `XO_CPFONT=1`. |
| Positions in 1/16 pixel | Words have even distances, and justified lines end exactly at the edge. |
| Line breaks for the whole paragraph | The breaks are chosen together, for the smallest gaps. This costs 2.6 % more layout time. |
| Repair of damaged chapters | Files that browsers accept also open here. |

**Checks.** `test.sh` compares about 1,480 pages with references and runs 28 CSS checks. `scripts/check-pages.py` looks for wrong pages in a complete library.

**Known gaps**

- The comparison with KOReader covers 40 random books (`tests/koreader/run.py`): 45 % of the chapter openings are the same, and 23 % differ only in line breaks.
- **Vertical text is missing** (`writing-mode`). Japanese novels and many books from Taiwan and Hong Kong ask for it. Now they have horizontal lines, readable but not as their makers wanted. It concerns no book of the library of 2026-12-30 (650 files, English and Vietnamese). One of the next two challenges (Human, 2026-12-30).
- **Fonts inside the book are not used** (`@font-face`: 23 of 650 books on 2026-12-30). The X4 can draw such fonts now, but the engine does not take them from the book. The other of the next two challenges.
- Small caps: a letter without a designed small capital becomes a smaller capital, with thinner lines. In the built-in Noto Sans these are 46 of 73 Vietnamese letters with marks and all Cyrillic letters, in Bitter Italic 32 Vietnamese letters. Bitter Regular has all of them.
- Narrow table columns cut words. In novels, this concerns plays that are set as a table.
- Scripts: Latin, Greek, Cyrillic, Chinese, Japanese and Korean are complete, also when a file stores the marks apart from the letters.
  - Hebrew and Yiddish are complete, also with vowel points, with a TTF or OTF font for the script on the card, for example Noto Serif Hebrew. The built-in Noto Sans has no Hebrew letters.
  - Arabic, Persian and Urdu are complete, also with all vowel marks, with a font for the script on the card: Noto Naskh Arabic, or Noto Nastaliq Urdu for Urdu in the Nastaliq style.
  - A page holds about 7 KB of text. At 8 pt, pages of joined scripts and of Hebrew end early. With all vowel marks, Arabic pages at 10 pt do too.
  - Ten Indic scripts are complete with a font for the script on the card: Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam and Sinhala. Tibetan, Meitei Mayek and the scripts of Java and Bali are not shaped.
  - Thai, Lao, Khmer and Myanmar are complete with a font for the script on the card, and the word list of the script in `fonts/words` for the ends of the lines.
- Hyphenation knows 14 languages. Czech is missing, because its patterns are under the GPL. A book cannot turn it on.

## 2. Delightful: fast and seamless

**Meaning.** Page turns are fast. They do not have to be faster than in CrossPoint 2.1.0, which is fast enough, but they must not become slower. The reader does not wait for the device. Work happens before it is needed, or while the reader reads. If a wait is not possible to avoid, the screen shows it at once.

**The heart of this goal: chapters are ready before the reader needs them.** Two features make reading feel seamless, more than any faster page turn:

- **Preparation in the background:** while a page shows, the next two chapters and the one before are laid out, with their images. Title pages and other short files do not count, so a reader can turn quickly to the first real chapter. The setting "Prepare Ahead" has 1, 2 or 4 chapters, or the whole book. There is no stop at a new chapter.
- **Prepare Book and Prepare Books:** a complete book, or the next five, are ready before the reading starts.

The project owner values these two most (2026-12-23). Keep them: a change that needs more memory or time must leave enough for them. Its result must be checked with fast page turns over a chapter end, from an empty cache.

| What the reader does | Result on the X4 |
|---|---|
| Turns a page | Drawn in 30-85 ms, then the screen needs about 0.5 s |
| Opens a prepared book | Drawn after about 0.5 s, then the screen needs about 0.5 s |
| Goes to the next chapter | The same as a page turn: it is ready before |
| Jumps to a chapter that is not ready | First page after about 0.9 s of layout (47 pages), 1.4 s (467 pages), no box |
| Opens a note | A panel over the page after 0.3-0.5 s, without a jump |
| Presses a button during background work | The work stops after 0-62 ms, 129 ms at most |
| Opens a book of 3.4 MB in one file for the first time | First page after about 8 s, the other 5,200 pages in the background |

| Enabler | What it gives |
|---|---|
| Layout once, read many times | A page turn reads a stored page. It does no layout. |
| Small memory (lean mode) | The layout works in the 48 KB frame buffer that CrossPoint lends. This is what makes the preparation possible on a device without extra RAM. |
| Pause and go on | A press stops the preparation, and it continues later from the same place. So the reader never feels it. |
| Glyph store | The letters of the last pages stay in memory, over a restart too. |
| Few accesses to the SD card | Caches for font tables, large pieces, short names in small folders. |
| Images decoded in advance | JPEG files are read directly from the book. |

**The level to keep: CrossPoint 2.1.0** (recorded on the same X4 on 2026-12-20, another book with short chapters, so only a rough comparison)

| | CrossPoint 2.1.0 | XOReader |
|---|---|---|
| Work before the refresh, for a page turn | At most about 0.17 s in quick turns, with the time of the finger | 0.03-0.09 s |
| Refresh | 0.50 s | 0.51 s |
| New chapter, first time, before the refresh | 0.35-1.04 s | As a page turn, when it is prepared |
| Free memory while reading | 93 KB | 114 KB |

**Agreed limits.** Background work may cost at most 0.2 s for a page turn. Better line breaks may cost at most 20 % of the layout time.

**Known gaps**

- The battery use of the background work is not measured.
- The first pages after a restart are slower, because the letters come from the card.

## 3. No surprises

**Meaning.** What is in the book is on a page. A function that works on one word works on every word. A limit of the device never removes text without a sign. The reading position survives every change.

**Be prepared for the worst** (project owner, 2026-12-24). The first book of a new reader is one that nobody tested. Each feature gets a hostile test: input that no reasonable book has, the limits of each table, and broken files.

| Enabler | What it gives |
|---|---|
| Every limit has a way out | A long paragraph, a full page list or a full table goes on in parts. Nothing is dropped. |
| Places in the source text | Reading position, bookmarks and clippings are places in the book, not page numbers. They stay correct after a change of the font. |
| Safe files | A cache file is complete or it does not exist, also after a power loss. |
| Memory checks before each large block | When memory is short, the work ends in order and is tried again later. |
| Page check (`xo-check`) | It computes the ink of each letter and finds text outside the page, lines over each other, lone words and empty pages. |
| Stress test (`tests/fuzz`) | Random books with strange CSS, all scripts and damage. Every word is counted. |

**Checks.** On 2026-12-23: 1,445,340 words of 12 books have their correct place. 1,500 random books gave no crash and no lost word. In 643 EPUB files, no page at 14 pt has letters outside the page.

**Not supported (Human, 2026-12-25):** a change of the SD card while the X4 is on. After sleep or a restart, each card works with its own settings, places and lists.

**Known gaps**

- There is no search in the text of a book. When it is built, it must find words with drop caps, hyphens at a line end, ligatures and small caps.
- Two of the 643 files have a chapter whose file is missing. The reader sees an empty chapter without an explanation.
- EPUB files with copy protection do not open.
- The sync with a real KOReader server is not tested.

## 4. Customizable

**Meaning.** Without a change by the reader, the book decides. Each setting changes one thing, shows its effect at once, and has a way back to the book's own style.

| Setting | Choices | Default on the X4 | Follows the book by default |
|---|---|---|---|
| Font family | Noto Sans, or any TTF or OTF font on the card, and one more for each script | Noto Sans | No: fonts of the book are not used |
| Weight of the text and of bold | 300-700 and 500-900, for variable fonts | 400 and 700 (Bitter: 500 and 700) | - |
| Text size | The sizes of the family | 14 pt | Yes: all sizes of the book are relative to it |
| Alignment | Justified, left, book | Justified | Yes: the book's own rules win over it |
| Line spacing | 7 steps, or the book | The book | Yes |
| First-line indent | Off, spaces, or the book | The book | Yes |
| Extra space after paragraphs | On, off | Off | Yes |
| Word and letter spacing | 50-200 %, 5 steps | 100 %, 0 | Yes |
| Side margins | Steps | The smallest | - |
| Drop caps, small caps, old-style figures, ligatures | On, off for each | On | Yes, if the font has them |
| Hyphenation | On, off | Off | No |
| Style of the book | On, off | On | Yes |
| Images | Show, black and white dots, description, none | Show | Yes |
| Smooth text, focus reading | On, off | Off | - |
| Library: sort of authors, series and titles, letter groups | First or last name, "The, A, An" kept, skipped or at the end, A to Z or Z to A | As the names show, A to Z | Yes: title, author and series come from the book, and "Edit Details" corrects them |

| Enabler | What it gives |
|---|---|
| Settings are CSS | Alignment and line spacing are a stylesheet of the reader, between the built-in one and the book. A special rule of the book wins where it should. |
| Live sample | The settings screen shows a page of the open book, 0.2 s after each change. |
| The place stays | The same text is on the page after a change of the settings. |
| Weights of variable fonts | Thicker or thinner text, kept for each font. |

**Known gaps**

- There is no single "as the book is" button, and no settings for one book only.

## When two goals disagree

These rules come from decisions during the work:

1. **Faithful before faster.** When a page turn is as fast as in CrossPoint 2.1.0, more speed is not worth a less faithful page.
2. **Complete before faithful.** Text stays on the page, also when the CSS moves it away or hides it by accident.
3. **Readable before faithful,** but only where the small page is the reason: limits for margins, indents and line heights.
4. **Justified is justified.** The right edge is always even, also with wide gaps.
5. **Fast enough before perfect.** A better page is welcome if the page turns stay fast and the work stays in the agreed limits.

## Not a goal

- Colors, animations, scripts, audio and video.
- `position: fixed`, `z-index`, `clip`, scroll areas.
- Technical books as the first target. Most books here are novels. Tables, code and formulas must be complete and readable, but their beauty comes later.
