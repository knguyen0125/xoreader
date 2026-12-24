#include "OtRtlData.h"
#include "OtShaperInternal.h"

// XOReader's part of the shaper for scripts from right to left. Hebrew: a port
// of HarfBuzz's hb-ot-shaper-hebrew.cc (see LICENSE). The letters go through the
// tables in the sequence of the text; shape() turns the glyphs around at its end.

namespace ot {

bool rtlCharData(const uint32_t cp, uint32_t* packed) {
  for (const rtl::Range& r : rtl::RANGES) {
    if (cp >= r.first && cp <= r.last) {
      *packed = rtl::PROPS[rtl::PROPS_INDEX[r.index + cp - r.first]];
      return true;
    }
  }
  return false;
}

bool rtlDecompose(const uint32_t ab, uint32_t* a, uint32_t* b) {
  for (const rtl::Decomposition& d : rtl::DECOMPOSITIONS) {
    if (d.ab == ab) {
      *a = d.a;
      *b = d.b;
      return true;
    }
  }
  return false;
}

// reorder_marks_hebrew(): patah or qamats, then sheva or hiriq, then meteg or
// another mark below: the last two change places.
void reorderHebrewMarks(GlyphInfo* marks, const unsigned count) {
  constexpr uint8_t PATAH = 20, QAMATS = 21, SHEVA = 22, HIRIQ = 23, METEG = 25, BELOW = 220;  // as OtRtlData.h has them
  for (unsigned i = 2; i < count; i++) {
    const uint8_t c0 = marks[i - 2].combiningClass(), c1 = marks[i - 1].combiningClass(), c2 = marks[i].combiningClass();
    if ((c0 == PATAH || c0 == QAMATS) && (c1 == SHEVA || c1 == HIRIQ) && (c2 == METEG || c2 == BELOW)) {
      const GlyphInfo t = marks[i - 1];
      marks[i - 1] = marks[i];
      marks[i] = t;
      break;
    }
  }
}

}  // namespace ot
