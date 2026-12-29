#pragma once

// XOReader: menus, titles and the status bar in scripts that the menu font of
// the firmware lacks (Chinese, Greek, Khmer...). The letters come from the same
// fonts as in a book: Noto Sans of the firmware, then the font of each script
// (XoScriptFonts). Nothing is loaded before the first such letter.

#if XO_ENGINE

class GfxRenderer;

namespace xoUi {

// Makes the fonts the backup of the menu font. It costs no memory and no time.
void attach(GfxRenderer& renderer);
// Ends that, and frees the memory.
void detach(GfxRenderer& renderer);
// Other fonts on the card, or another choice: the next letter looks again.
void reset();
// After each screen: closes the font files and frees what only a word needs.
void rest();

// A font needs its index first, which takes some seconds and much memory. The main
// loop does it, with a message, when no book is open. True: the screen must be drawn again.
bool wantsWork();
bool work(GfxRenderer& renderer);

}  // namespace xoUi

#endif  // XO_ENGINE
