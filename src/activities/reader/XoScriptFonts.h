#pragma once

// XOReader: the backup fonts. A letter that the reading font does not have comes
// from the font of its kind (Khmer, Chinese, Japanese..., all others). The
// reader can choose a font for each kind; "automatic" takes a good one from the
// card. The engine asks for a font only when a book has such a letter.

#if XO_ENGINE

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace xoScripts {

struct Font {
  std::string name;     // of the family; empty: the kind has no font
  std::string dir;
  bool vector = false;  // TTF or OTF
  bool chosen = false;  // by the reader: it goes before the reading font
  uint32_t print = 0;   // changes with the font; 0: none
};
// The font for a kind (freeink::book::letterKinds) next to the reading font `mainDir`.
Font fontFor(int kind, const std::string& mainDir);
// A number that changes with each of these fonts. It is asked at each page turn,
// so the last answer stays until the choice changes. `again`: look at the fonts on
// the card (no book is open, so there can be new ones).
uint32_t print(const std::string& mainDir, bool again = false);

// For the settings: the kinds that a font on the card has, the families for a
// kind, and the choice of the reader ("": automatic).
uint32_t kindsOnCard();
uint32_t kindsOf(const std::string& family);  // one bit for each kind that a font on the card has
std::vector<std::string> familiesFor(int kind);
std::string choice(int kind);
void choose(int kind, const std::string& family);

// The word list for a script (Thai, Lao, Khmer, Myanmar) that all fonts share; empty: none.
std::string words(int kind, uint32_t* bytes);

// A font that cannot be used: until the next start nobody asks for it again.
void giveUp(const std::string& dir, bool untilNextBook = false);
void nextBook();  // the fonts that the reader did not wait for get a new chance

// What the fonts have is read from them once, and a start takes it from a file. So a
// font that somebody replaced under its old name is found here, in the background: one
// family after the other. True: nothing is left to do. A change of the families shows
// when the next book opens.
bool check(const std::function<bool()>& stop);
void checkAgain();  // the fonts on the card changed while the X4 is on

}  // namespace xoScripts

#endif  // XO_ENGINE
