# Extend FreeInkBook as the book engine

* Status: accepted
* Deciders: XOReader project owner
* Date: 2026-12-20

## Context and Problem Statement

XOReader is built on the FreeInk SDK. It needs a book engine that applies a book's CSS correctly (aim "Correct") and normalizes bad CSS (aim "Delightful"). Must XOReader extend the SDK's engine, FreeInkBook, or write a new engine?

The baseline of 2026-12-20 (`baseline/README.md`, now only in the git history (tag `before-one-repo` of crosspoint-plugin)) measured FreeInkBook `3b5b9b6` as it is:

| Area | Result |
|---|---|
| Container, OPF, TOC, streaming parse | 63 SE-style books, 2,841 chapters, **0 failed chapters** |
| Layout and page cache | 51,553 pages; median 0.47 ms per page on the computer; layout arena peak about 95 KB (SMALL profile) |
| Line breaking, hyphenation, justification | Correct in the sample pages (UAX #14, en-US patterns) |
| Vietnamese text | Correct |
| Standard Ebooks CSS | **8 of 21 probe checks pass**, 3 of them by accident |

The CSS failures have few causes:

1. `css/Css.cpp` (428 lines) matches only the last part of a selector (`hgroup > h5 + p` becomes `p`). This one design choice causes the wrong body size, the missing indents, the upright `<i>` and the bold verse.
2. Built-in tag styles are C++ code in `ChapterLayout.cpp` (for example, every `blockquote` is italic), not a stylesheet with a lower cascade origin.
3. Some properties are missing: `display` other than `none`, `padding`, a negative `text-indent`, `position`, small caps, alignment inherited into child blocks.

## Decision Drivers

* Correct CSS for Standard Ebooks and for normal commercial books
* Keep what works: the parser, layout, page cache, position anchors and host tests
* Build on the FreeInk SDK
* Fit the X4: arena memory, no document tree

## Considered Options

1. **Extend FreeInkBook**: replace its CSS part and its built-in tag styles; keep the rest
2. **New engine**: write a new book engine, and port parts from CrossPoint (MIT)

## Decision Outcome

Chosen option: **1, extend FreeInkBook**, because the baseline shows that its pipeline works and that its failures are concentrated in the CSS part. Replacing that part is much smaller than writing and testing a new parser, layout and cache.

### Scope of the extension

| Part | Change |
|---|---|
| CSS selector matching | Replace: compound selectors, descendant, child, adjacent and general sibling, `:first-child`, attribute selectors. No document tree: match against the stack of open elements and the previous siblings at each depth. |
| Cascade | Add origins: built-in (user agent) < reader settings (user) < book (author), with `!important` in the order the CSS cascade defines |
| Built-in tag styles | Move from C++ code to a built-in stylesheet in the user-agent origin |
| Properties | Add, in order of visible effect: inherited `text-align`, `display: block`, `padding`, negative `text-indent`, `font-variant` (small caps, through the font work of ADR 0001 and ADR 0002) |
| Parser, layout, page cache, fonts | Keep. Change only where the CSS work needs it. |

### Positive Consequences

* The proven parts stay, with their host tests.
* The SE probe and the 63-book corpus run are the acceptance tests for each change.
* Fixes in FreeInkBook can go upstream to the FreeInk SDK.

### Negative Consequences

* XOReader depends on FreeInkBook's internal design (arenas, `PageSink`, `FIBP` cache). A large change there needs agreement with the SDK, or XOReader carries a fork.
* Full selector matching needs more memory for each open element (previous siblings and attributes). **The cost on the X4 is not measured.** The project chose to start the CSS work in the simulator before the X4 bring-up spike, so the CSS work must report its arena use, and the X4 spike must follow before the CSS work is called done.

### Follow-up decisions

* Where the FreeInkBook changes live: upstream pull requests, a fork of the FreeInk SDK as the submodule, or a copy inside XOReader. Decide before the first code change.
* The X4 bring-up spike: measure the extended engine on the device.

## Pros and Cons of the Options

### 1. Extend FreeInkBook (chosen)

* Good, because 0 failed chapters in 2,841 shows a sound parser, layout and cache.
* Good, because the CSS failures are in one file and a few built-in styles.
* Good, because it stays on the FreeInk SDK, as the project intends.
* Bad, because XOReader inherits FreeInkBook's design limits (for example, one style for each run of text).

### 2. New engine

* Good, because it can be designed for ADR 0001 (glyph tokens) and full CSS from the start.
* Good, because CrossPoint's CSS cascade (MIT) can be ported.
* Bad, because it must rebuild and test a parser, layout, cache and position model that FreeInkBook already has.
* Bad, because it leaves the SDK's book code behind.

## Links

* Baseline: FreeInk SDK as it is (`baseline/README.md`, in the git history)
* [ADR 0001: Render text with a hybrid glyph path](0001-render-text-with-a-hybrid-glyph-path.md)
* [ADR 0002: Use pre-rendered bitmap fonts](0002-use-pre-rendered-bitmap-fonts.md)
* FreeInk SDK `libs/book/FreeInkBook/src/css/Css.cpp`, `src/layout/ChapterLayout.cpp`
