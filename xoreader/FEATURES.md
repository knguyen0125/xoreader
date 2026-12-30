# What makes XOReader different

XOReader is a firmware for Xteink-class e-readers. It is built on CrossPoint, and it replaces the part that opens, lays out and draws books. This page lists what a reader gets from that, and what XOReader does not do better.

**The comparison is with CrossPoint 2.1.0 as it is in this repository** (its commit `f446f5ee` of 2026-12-08). Each statement about CrossPoint comes from its code or its user guide. Newer versions can do more. [KOReader](https://github.com/koreader/koreader) is the model for the pages, but it does not run on these small devices.

## In short

| # | Feature | For the reader |
|---|---|---|
| 1 | [Chapters are ready before you need them](#1-chapters-are-ready-before-you-need-them) | A new chapter is only a page turn. There is no "Indexing" in normal reading. |
| 2 | [Pages follow the design of the book](#2-pages-follow-the-design-of-the-book) | Verse, letters, title pages and tables look as their makers wanted. |
| 3 | [Letters of a printed book](#3-letters-of-a-printed-book) | Real small capitals, old-style figures, large drop caps, letters for code |
| 4 | [Notes open over the page](#4-notes-open-over-the-page) | You read an endnote and stay in the sentence. |
| 5 | [A library with authors and series](#5-a-library-with-authors-and-series) | You find the next book of a series, and correct wrong details on the device. |
| 6 | [Tested with books that nobody expects](#6-tested-with-books-that-nobody-expects) | No lost words, also in strange and damaged files |

## 1. Chapters are ready before you need them

| | XOReader | CrossPoint 2.1.0 |
|---|---|---|
| While you read | Completes the open chapter, then prepares the next two and the one before, with their images | Completes the open chapter |
| Next chapter | Ready: a page turn, drawn in 30-85 ms | Its layout starts when you open it: 0.35-1.04 s before the screen changes |
| Before a trip | "Prepare Book" and "Prepare Books" make complete books ready | - |
| A press during this work | The work stops after 0-62 ms (129 ms at most) and goes on later from the same place | The work goes in small steps |
| A large image for the first time | The page shows after 0.1 s with an empty frame, and the image follows after about 2 s | Not measured |

A book that is prepared opens in 0.5 s, plus the screen refresh. The setting "Prepare Ahead" has 1, 2 or 4 chapters, or the whole book.

**Not faster:** a normal page turn. The refresh of the screen takes 0.5 s in both, and it is most of the time.

## 2. Pages follow the design of the book

Both read the style sheets of a book. XOReader reads more of them:

| CSS | XOReader | CrossPoint 2.1.0 |
|---|---|---|
| Selectors | Also `+`, `~`, `[attribute]`, `:first-child`, `:not()`, `:has()`, `::before`, `::after`, and `@media` | Elements, classes, ids, descendants and children. A first letter only for drop caps. |
| Line height and letter spacing of the book | Yes | The settings of the reader only |
| Orphans and widows | As the book asks, and `page-break-inside` | Fixed rules |
| Floats | Images, and blocks with a width: the text flows around them | Drop caps |
| Tables with joined cells (`colspan`, `rowspan`) | Stay tables | The cells of such a row go below each other |
| Formulas (MathML) | In one line, complete: `(a + b)/c`, small letters for x² and β₁, limits of sums, marks on letters | The letters only: a fraction loses its line |
| Progressive JPEG pictures | In full sharpness | At 1/8 of the sharpness |
| The reader's own settings | A style sheet between the built-in one and the book, so a special rule of the book still wins | Values that are applied to the text |

The complete list, with what is missing and why, is [CSS-SUPPORT.md](CSS-SUPPORT.md). Without a rule of the book, the page has the defaults of KOReader.

**Lines.** Both choose the line breaks of a paragraph together, for small gaps. XOReader also places each word in steps of 1/16 pixel, so a justified line ends exactly at the edge.

## 3. Letters of a printed book

The X4 reads TTF and OTF fonts directly. It draws each letter once, and keeps it on the card for the next pages.

| | XOReader | CrossPoint 2.1.0 |
|---|---|---|
| Small capitals | Drawn by the font's designer, in the built-in font too. A letter that the designer left out becomes a smaller capital: in the built-in font these are most Vietnamese letters with marks, and Cyrillic. | Capitals in a smaller size |
| Old-style figures and fractions | Yes | - |
| Drop caps | Letters in their real size, over two lines, with marks as in Ế and tails as in Q | A letter of the text font, enlarged by the device |
| Notes, headings and drop caps | Each has a font file in its size | The nearest size |
| Code | Monospace letters | The text font. Fonts of the book only on devices with more memory. |
| Fonts from the internet | TTF and OTF files on the X4, in every size, with real small capitals and drop caps. Copy them into the folder `fonts`: a folder for each font is not necessary. For a variable font, you choose the weight of the text and of bold. The font in the firmware is one of these too. | On the X4 only fonts that a computer converted |
| Hyphens | 14 languages: also Dutch, Danish and Norwegian | 11 languages |
| A font for each script | One font for reading, another for Chinese, for Khmer, for Arabic... The X4 finds them on the card and loads one only when a book has such letters. Titles in menus and in the Library use them too. All 19 scripts can be in one book. | One font for all letters |
| Vertical lines for Chinese and Japanese | As the book asks, or always, or never. With ruby, marks beside words, combined digits, drop caps, and the forms of the font for vertical lines. | - |
| Chinese characters of each region | The forms of Japan, Korea, mainland China, Taiwan or Hong Kong, with the right place of 。and 、 | One form for all books |
| Thai, Lao, Khmer, Myanmar | Yes, with any TTF or OTF font of the script, and one word list for each script in `fonts/words` | - |
| Indic scripts | Yes, with CrossPoint's shaper | Yes |
| Hebrew | Yes, with vowel points, and lists, tables and drop caps from the right. It needs a font on the card. | Yes. Its lists and tables were not compared. |
| Arabic, Persian and Urdu | Yes, with vowel marks in their places, numbers inside the sign of a verse, and Urdu in the Nastaliq style. Font families for the card. | Joined letters and direction |

**The built-in Noto Sans has everything of this table except the letters of other scripts.** Chinese, Hebrew, Khmer and the others need a font on the SD card.

Any other TTF font can be copied: all 2,073 families of Google Fonts with letters were tested. A new font needs up to about 30 seconds once, and Back ends this wait. A font that cannot be used gives a message, and the font before stays.

Variable OTF fonts (`CFF2`) and collections (`.ttc`) do not work.

## 4. Notes open over the page

| | XOReader | CrossPoint 2.1.0 |
|---|---|---|
| Footnote or endnote | A panel at the top or bottom of the page, after 0.3-0.5 s. The place of the note stays visible. | A jump to the page of the note, then Back |
| Definition of a word | The same panel | A screen of its own |

Only the note is laid out, not its chapter. This matters for books with hundreds of pages of endnotes. The first note of a large file takes about 1.2 s more.

## 5. A library with authors and series

| | XOReader | CrossPoint 2.1.0 |
|---|---|---|
| Series | A tab of its own, the books in the order of their numbers | - |
| Authors | Letter, author, books. A book with two authors shows under both. | Authors with their books |
| Progress | Each row shows it in % | - |
| After the last page | The next book of the series, then the same author, books in progress, and files of the folder | The next files of the folder |
| Sort | Authors by first or last name. "The, A, An" kept, skipped or at the end, for series and titles. | Authors by last name |
| Wrong details in a book | "Edit Details" on the device: title, author, series and number. The book file does not change. | Only on a computer |

The series comes from the EPUB 3 details of the book, or from Calibre. Your corrections are in a plain text file on the card, and they stay when you delete the cache.

## 6. Tested with books that nobody expects

XOReader must survive the first book of a person that nobody tested. These checks exist for it:

| Check | Last result (2026-12-24) |
|---|---|
| Place of each word, compared with the source of the book | 1,445,986 words, 0 wrong |
| Page check: it looks for text outside the page, lines over each other and lone words | 643 EPUB files, 3.4 million pages at three sizes. It finds the known gaps in [GOALS.md](GOALS.md). |
| Random books with strange CSS, all scripts and damaged files | 144 in each test run: no crash, no lost word |
| Loss of power at random writes to the SD card | About 700 in each test run: no damaged file |

XOReader also repairs problems that a reader only feels as "slow" or "broken":

- **Damaged chapters:** missing end tags and similar faults that browsers accept.
- **Font files in many pieces on the card:** the X4 joins them in the background.
- **Cards with reserved FAT32 bits:** the card library read or cut files wrongly. It has six repairs now.

## The same in both

Reading position, bookmarks and clippings that stay correct after a change of the font, the StarDict dictionary, KOReader sync, file transfer, themes, sleep screens, Bluetooth page turners. XOReader uses CrossPoint's code for most of this.

## Where CrossPoint 2.1.0 is better

| Topic | CrossPoint | XOReader |
|---|---|---|
| Fonts inside a book | On devices with external memory | Not used |
| Devices | Many | Tested on the Xteink X4 only |
| Age | Many users for a long time | One reader until now |

## Keep this page honest

1. Add a feature only when it works on the X4, or say where it was tested.
2. Compare with CrossPoint's code, not from memory. Write the version at the top of this page again.
3. When CrossPoint gets the same feature, move the line to "The same in both".
