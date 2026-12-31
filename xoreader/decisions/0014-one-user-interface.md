# 0014. One user interface, no themes

Date: 2026-12-31. Status: accepted (Human).

## Context

CrossPoint offers five UI themes and two styles of the reader menu. Each screen must work in all of them, and each one has other places for the same thing. XOReader has one goal: the reader forgets the device. Flash was 98.3 % full.

## Decision

- One look and one reader menu. The settings "UI Theme" and "Reader Menu Style" go out, with their code.
- Buttons keep their places: 1 back, 2 select, 3 up, 4 down, and the side buttons do the same as 3 and 4. New functions never move an old one.
- Hold 2 on a page selects: words, notes or a clipping. A visible strip shows which one, and hold 2 switches. The book keeps the choice.
- Rows are in the sequence of their use. Known terms stay as labels.
- No popup for something that the page already shows. All others go away alone.
- Touch: a swipe on a page only turns it. Three layouts of tap zones: Default, Kindle, Kobo.

## Consequences

- The themes gave back 32 KB of flash.
- A merge from CrossPoint has conflicts in the deleted files and in the screens that XOReader replaces. Keep the files deleted.
- Readers who like another theme lose it.
