// XOReader: vertical lines of Chinese and Japanese.
//
// The layout works on a page that lies on its side: it sees lines from left to
// right, and knows only that some characters are one em long in their line. The
// renderer draws this page turned by 90 degrees to the right. Latin letters and
// digits lie on their side then. Chinese characters, kana and most of their
// marks stand up again: they have the bit kFormUpright on their number, and the
// font may have a form of its own for them (GSUB "vert").
#pragma once

#include <stdint.h>

#include "text/LetterKinds.h"

namespace freeink {
namespace book {
namespace vertical {

enum Way : uint8_t { kOnSide, kStands, kWithForm };  // kWithForm: stands when the font has a vertical form, else on its side

inline Way wayOf(uint32_t cp) {
  struct Range {
    uint16_t first, last;
    uint8_t way;
  };
  static constexpr Range kRanges[] = {
#include "text/VerticalRanges.inc"
  };
  if (cp < 0xA7) return kOnSide;
  if (cp > 0xFFFF) return (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD) || (cp >= 0x1B000 && cp <= 0x1B2FF) ? kStands : kOnSide;
  if (cp >= 0x3400 && cp <= 0x9FFF) return kStands;
  uint32_t lo = 0, hi = sizeof(kRanges) / sizeof(kRanges[0]);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (cp < kRanges[mid].first) hi = mid;
    else if (cp > kRanges[mid].last) lo = mid + 1;
    else return static_cast<Way>(kRanges[mid].way);
  }
  return kOnSide;
}

// The number to measure and to draw for a character in a vertical line.
inline uint32_t number(uint32_t cp, bool verticalLine) {
  return verticalLine && wayOf(cp) != kOnSide ? cp | letterKinds::kFormUpright : cp;
}

// The writing of a book: only Chinese and Japanese ones have vertical lines here.
inline bool possible(const char* language) {
  const letterKinds::Region r = letterKinds::regionOf(language);
  return r != letterKinds::kNoRegion && r != letterKinds::kKorea;
}

// The size of letters that share the space of one (text-combine-upright).
constexpr uint16_t combinedSize(uint16_t sizePx, uint32_t letters) {
  return letters <= 2 ? sizePx : static_cast<uint16_t>(sizePx * (letters == 3 ? 68 : 50) / 100);
}

// The em box of a standing character, in % of the size: so far is its top above the baseline.
constexpr int kTopPct = 88;

}  // namespace vertical
}  // namespace book
}  // namespace freeink
