#pragma once

// FreeInk SDK — Liang-pattern hyphenation for FreeInkBook.
//
// The matcher runs over FIBH data compiled offline by tools/hyphc.py from TeX
// hyph-utf8 pattern files. The data is borrowed, not copied, and matching
// allocates nothing: it walks a tree of letters.
//
// Hyphenation points are offered to the line breaker as soft breaks, weighted
// below real break opportunities; the hyphen glyph is added at render time
// and never enters the chapter text, so position anchors are unaffected.

#include <stdint.h>

namespace freeink {
namespace book {

class Hyphenator {
 public:
  // Validates and adopts FIBH data (borrowed; must outlive the Hyphenator).
  bool init(const uint8_t* data, uint32_t len);
  bool ready() const { return data_ != nullptr; }

  // Finds allowed break positions inside `word` (a run of letter bytes,
  // ASCII case-insensitive). Positions are byte offsets into `word` where a
  // line may break (hyphen rendered before the break). Respects the fewest
  // letters before the first and after the last break, which the language
    // sets. Returns the number of positions written to `out` (at most
  // `outCap`), in increasing order.
  uint8_t breakPositions(const char* word, uint32_t wordLen, uint8_t* out,
                         uint8_t outCap) const;

 private:
  const uint8_t* data_ = nullptr;
  uint32_t root_ = 0;     // the root node
  uint32_t values_ = 0;   // the offsets of the lists of values, then the lists
  uint32_t listsAt_ = 0;  // from values_
  uint8_t leftMin_ = 2;
  uint8_t rightMin_ = 3;

  static constexpr uint32_t kMaxWord = 64;  // bytes — Cyrillic runs 2 bytes/char
};

// The patterns for a language tag ("en-GB", "deu"), or nullptr. Unknown
// languages have none: the patterns of another one give wrong hyphens
// (Vietnamese words are single syllables, for example).
const uint8_t* hyphenationFor(const char* language, uint32_t* len);
// Whether two tags are the same language ("en-US" and "eng").
bool sameLanguage(const char* a, const char* b);

}  // namespace book
}  // namespace freeink
