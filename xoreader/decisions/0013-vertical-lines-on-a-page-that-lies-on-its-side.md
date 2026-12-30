# Vertical lines on a page that lies on its side

* Status: accepted (Human, 2026-12-30)

## Context and Problem Statement

Japanese novels, and many books from Taiwan and Hong Kong, have vertical lines (`writing-mode: vertical-rl`). XOReader showed them with horizontal lines. The layout has 7,000 lines of code, and all of them think in lines from left to right. How can it make vertical lines without a second layout?

## Considered Options

* A second direction in each part of the layout.
* The layout works on a page that lies on its side, and the renderer turns it. Witch Reader showed on the same chip that this is possible.

## Decision Outcome

The second one.

* **Layout.** `turnPage` gives the layout a page with width and height exchanged. It knows only one more thing: a character that stands is one em long in its line (`text/Vertical.h`, with the table of Unicode UAX #50).
* **Page.** The runs keep their places on the page that lies on its side (`Page::vertical`). Images, borders and links go to their places on the page itself (`standUp`), so the code for pictures and links does not know about it.
* **Drawing.** `PageRenderer::turned` gives the turned frame. A standing character goes to the page itself, with the form of the font for vertical lines (GSUB `vert`).
* **When.** The CSS of `<html>` or `<body>` decides, for each chapter. "Vertical Text" in Text Settings can turn it on or off. Only for Chinese and Japanese books.
* **Panel.** Notes and definitions have horizontal lines: a panel is low and wide (Human).
* **Buttons.** The next page is on the same button as in all books (Human). In the selection of words, Up and Down go along the line, Left and Right go to another line.

### Positive Consequences

* Lists, tables, boxes, ruby, drop caps, floats and page breaks work without code of their own. Novels, laid out as vertical books, had no word at a wrong place.
* A page with horizontal lines takes the same way as before.

### Negative Consequences

* Each code that walks along a run must ask with `vertical::number(cp, page.vertical)`, or its widths are wrong. The drop caps showed that.
* `vertical-lr` (Mongolian) shows as horizontal. `text-orientation` is not read.
* `text-combine-upright` takes at most three letters: no font file is small enough for four.
