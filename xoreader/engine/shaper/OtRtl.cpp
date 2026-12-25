#include <algorithm>
#include <cstring>
#include <iterator>

#include "OtRtlData.h"
#include "OtShaperInternal.h"

// XOReader's part of the shaper for scripts from right to left: a port of HarfBuzz's
// hb-ot-shaper-hebrew.cc and hb-ot-shaper-arabic.cc (see LICENSE). The letters go through the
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

// The Hebrew letters with points are never the result (composition exclusions).
bool rtlCompose(const uint32_t a, const uint32_t b, uint32_t* ab) {
  for (const rtl::Decomposition& d : rtl::DECOMPOSITIONS) {
    if (d.ab < 0x0700 && d.a == a && d.b == b) {
      *ab = d.ab;
      return true;
    }
  }
  return false;
}

// reorder_marks_arabic() (UTR #53): a hamza and other marks of the letter itself
// go before the vowels.
void reorderArabicMarks(GlyphInfo* marks, const unsigned count) {
  const auto ofLetter = [](const uint32_t u) {
    static constexpr uint16_t MARKS[] = {0x0654, 0x0655, 0x0658, 0x06DC, 0x06E3, 0x06E7, 0x06E8, 0x08CA, 0x08CB, 0x08CD, 0x08CE, 0x08CF, 0x08D3, 0x08F3};
    return std::find(std::begin(MARKS), std::end(MARKS), u) != std::end(MARKS);
  };
  unsigned start = 0, i = 0;
  for (unsigned cc = 220; cc <= 230; cc += 10) {
    while (i < count && marks[i].combiningClass() < cc) i++;
    if (i == count) break;
    if (marks[i].combiningClass() > cc) continue;
    unsigned j = i;
    while (j < count && marks[j].combiningClass() == cc && ofLetter(marks[j].codepoint)) j++;
    if (i == j) continue;
    std::rotate(marks + start, marks + i, marks + j);
    // The classes stay in ascending order.
    for (const unsigned end = start + j - i; start < end; start++) {
      marks[start].unicodeProps = static_cast<uint16_t>((marks[start].unicodeProps & 0xFF) | (cc == 220 ? 22 : 26) << 8);
    }
    i = j;
  }
}

namespace {

enum Joining : uint8_t { NEITHER, LEFT, RIGHT, BOTH, TRANSPARENT };
// In the sequence of Plan::useTopographicalMasks.
enum Form : uint8_t { ISOL, INIT, MEDI, FINA, NONE };

Joining joiningOf(const GlyphInfo& g) {
  if (g.codepoint == 0x200C) return NEITHER;
  if (g.codepoint == 0x200D) return BOTH;
  const uint32_t u = g.codepoint;
  if (u < 0x0600 || u > 0x08FF || (u >= 0x0780 && u < 0x0870)) return g.genCat() == gc::NON_SPACING_MARK || g.genCat() == gc::FORMAT ? TRANSPARENT : NEITHER;
  return static_cast<Joining>(charData(u).indicCategory);
}

}  // namespace

// Languages with Arabic letters that OtUnicodeData.h does not have.
const uint32_t* arabicLanguage(const char* code) {
  static constexpr struct {
    char code[4];
    uint32_t tags[3];
  } LANGUAGES[] = {{"ar", {tag("ARA "), 0, 0}}, {"arz", {tag("ARA "), 0, 0}}, {"fa", {tag("FAR "), 0, 0}}, {"prs", {tag("DRI "), tag("FAR "), 0}},
                   {"ur", {tag("URD "), 0, 0}}, {"pnb", {tag("PNB "), 0, 0}}, {"ps", {tag("PAS "), 0, 0}}, {"ug", {tag("UYG "), 0, 0}},
                   {"ku", {tag("KUR "), 0, 0}}, {"ckb", {tag("KUR "), 0, 0}}};
  for (const auto& l : LANGUAGES) {
    if (strcmp(l.code, code) == 0) return l.tags;
  }
  return nullptr;
}

// arabic_joining(): the state machine without the states for Syriac.
void arabicSetupMasks(const Plan& plan, Buffer& buffer) {
  GlyphInfo* before = nullptr;
  Form form = NONE;       // of `before`
  bool reaches = false;   // `before` can join with the next letter
  const auto set = [&plan](GlyphInfo* g, const Form f) {
    if (g != nullptr && f != NONE) g->mask |= plan.useTopographicalMasks[f];
  };
  for (GlyphInfo& g : buffer.info) {
    const Joining joining = joiningOf(g);
    if (joining == TRANSPARENT) continue;
    const bool joins = reaches && (joining == RIGHT || joining == BOTH);
    if (joins) form = form == FINA ? MEDI : INIT;
    set(before, form);
    before = &g;
    form = joining == NEITHER ? NONE : joins ? FINA : ISOL;
    reaches = joining == LEFT || joining == BOTH;
  }
  set(before, form);
}

}  // namespace ot
