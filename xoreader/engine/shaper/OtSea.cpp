#include <algorithm>

#include "OtSeaData.h"
#include "OtSeaMachines.h"
#include "OtShaperInternal.h"
#include "OtSort.h"

// XOReader's part of the shaper: Thai, Lao, Khmer and Myanmar. A port of
// HarfBuzz's hb-ot-shaper-thai.cc, hb-ot-shaper-khmer.cc and
// hb-ot-shaper-myanmar.cc with their syllable machines (see LICENSE).

namespace ot {

namespace {

namespace cat {
constexpr uint8_t C = 1, IV = 2, H = 4, A = 9, GB = 10, DOTTEDCIRCLE = 11, Ra = 15, CS = 18, VBlw = 21, VPre = 22, As = 32, MR = 36,
                  VS = 40;
}
// Types of a syllable, the same for both scripts. 0 is one with a consonant.
constexpr uint8_t BROKEN = 1, OTHER = 2;
constexpr uint8_t NO_REPHA = 255;

template <typename Scan>
void setupSyllables(Buffer& buffer, Scan scan) {
  const unsigned len = buffer.len();
  unsigned serial = 1;
  for (unsigned p = 0; p < len;) {
    uint8_t type = OTHER;
    unsigned length = scan(p, len - p, &type);
    if (length == 0) length = 1;
    if (type == BROKEN) buffer.hasBrokenSyllable = true;
    for (unsigned i = p; i < p + length; i++) buffer.info[i].syllable = GlyphInfo::packSyllable(serial, type);
    if (++serial == 16) serial = 1;
    p += length;
  }
}

// reorder_consonant_syllable()
void reorderKhmer(const Plan& plan, Buffer& buffer, const unsigned start, const unsigned end) {
  auto& info = buffer.info;
  const uint32_t postBase = plan.indicMasks[Plan::BLWF] | plan.indicMasks[Plan::ABVF] | plan.indicMasks[Plan::PSTF];
  for (unsigned i = start + 1; i < end; i++) info[i].mask |= postBase;
  unsigned coengs = 0;
  for (unsigned i = start + 1; i < end; i++) {
    if (info[i].category == cat::H && coengs <= 2 && i + 1 < end) {
      coengs++;
      if (info[i + 1].category == cat::Ra) {
        // Coeng and Ro go to the start.
        info[i].mask |= plan.indicMasks[Plan::PREF];
        info[i + 1].mask |= plan.indicMasks[Plan::PREF];
        buffer.moveGlyph(i, start);
        buffer.moveGlyph(i + 1, start + 1);
        for (unsigned j = i + 2; j < end; j++) info[j].mask |= plan.khmerCfarMask;
        coengs = 2;
      }
    } else if (info[i].category == cat::VPre) {
      buffer.moveGlyph(i, start);
    }
  }
}

bool isConsonant(const GlyphInfo& g) {
  constexpr uint64_t FLAGS =
      flag(cat::C) | flag(cat::CS) | flag(cat::Ra) | flag(cat::IV) | flag(cat::GB) | flag(cat::DOTTEDCIRCLE);
  return !g.ligated() && ((FLAGS >> g.category) & 1);
}

// initial_reordering_consonant_syllable()
void reorderMyanmar(Buffer& buffer, const unsigned start, const unsigned end) {
  auto& info = buffer.info;
  const bool reph = start + 3 <= end && info[start].category == cat::Ra && info[start + 1].category == cat::As &&
                    info[start + 2].category == cat::H;
  unsigned base = start;
  for (unsigned i = reph ? start + 3 : start; i < end; i++) {
    if (isConsonant(info[i])) {
      base = i;
      break;
    }
  }
  unsigned i = start;
  for (; i < start + (reph ? 3u : 0u); i++) info[i].position = ipos::AFTER_MAIN;
  for (; i < base; i++) info[i].position = ipos::PRE_C;
  if (i < end) info[i++].position = ipos::BASE_C;
  uint8_t pos = ipos::AFTER_MAIN;
  for (; i < end; i++) {
    const uint8_t c = info[i].category;
    if (c == cat::MR) {
      info[i].position = ipos::PRE_C;
    } else if (c == cat::VPre) {
      info[i].position = ipos::PRE_M;
    } else if (c == cat::VS) {
      info[i].position = info[i - 1].position;
    } else if (pos == ipos::AFTER_MAIN && c == cat::VBlw) {
      pos = ipos::BELOW_C;
      info[i].position = pos;
    } else if (pos == ipos::BELOW_C && c == cat::A) {
      info[i].position = ipos::BEFORE_SUB;
    } else {
      if (pos == ipos::BELOW_C && c != cat::VBlw) pos = ipos::AFTER_SUB;
      info[i].position = pos;
    }
  }
  stableSort(info.data() + start, info.data() + end,
             [](const GlyphInfo& a, const GlyphInfo& b) { return a.position < b.position; });

  // Several left vowels: the last one is the first on the page.
  unsigned first = end, last = end;
  for (unsigned k = start; k < end; k++) {
    if (info[k].position != ipos::PRE_M) continue;
    if (first == end) first = k;
    last = k;
  }
  if (first < last) {
    buffer.reverseRange(first, last + 1);
    unsigned from = first;
    for (unsigned k = first; k <= last; k++) {
      if (info[k].category != cat::VPre) continue;
      buffer.reverseRange(from, k + 1);
      from = k + 1;
    }
  }
}

}  // namespace

bool seaCharData(const uint32_t cp, uint32_t* packed) {
  for (const sea::Range& r : sea::RANGES) {
    if (cp >= r.first && cp <= r.last) {
      *packed = sea::PROPS[sea::PROPS_INDEX[r.index + cp - r.first]];
      return true;
    }
  }
  return false;
}

bool seaDecompose(const Script script, const uint32_t ab, uint32_t* a, uint32_t* b) {
  if (script == Script::Khmer && (ab == 0x17BE || ab == 0x17BF || ab == 0x17C0 || ab == 0x17C4 || ab == 0x17C5)) {
    *a = 0x17C1;  // the left part of a vowel with two parts
    *b = ab;
    return true;
  }
  for (const auto& d : sea::DECOMPOSITIONS) {
    if (d.ab == ab) {
      *a = d.a;
      *b = d.b;
      return true;
    }
  }
  return false;
}

bool seaCompose(const uint32_t a, const uint32_t b, uint32_t* ab) {
  for (const auto& d : sea::DECOMPOSITIONS) {
    if (d.a == a && d.b == b) {
      *ab = d.ab;
      return true;
    }
  }
  return false;
}

// preprocess_text_thai(): SARA AM is NIKHAHIT and SARA AA, and NIKHAHIT goes
// below the marks before it. The Lao letters are 0x80 behind the Thai ones.
void thaiPreprocess(Buffer& buffer) {
  const auto isAm = [](const uint32_t u) { return (u & ~0x80u) == 0x0E33; };
  const auto isAbove = [](uint32_t u) {
    u &= ~0x80u;
    return (u >= 0x0E34 && u <= 0x0E37) || (u >= 0x0E47 && u <= 0x0E4E) || u == 0x0E31 || u == 0x0E3B;
  };
  // The letters with their marks, for the caller: no lookup of these scripts
  // works on syllables.
  const auto number = [&buffer] {
    unsigned serial = 1;
    for (GlyphInfo& g : buffer.info) {
      if (!g.isUnicodeMark() && ++serial == 16) serial = 1;
      g.syllable = GlyphInfo::packSyllable(serial, 0);
    }
  };
  if (std::none_of(buffer.info.begin(), buffer.info.end(), [&](const GlyphInfo& g) { return isAm(g.codepoint); })) return number();
  std::vector<GlyphInfo>& out = buffer.scratch;
  out.clear();
  for (const GlyphInfo& g : buffer.info) {
    if (out.size() + 2 > buffer.maxLength) {
      buffer.successful = false;
      return;
    }
    if (!isAm(g.codepoint)) {
      out.push_back(g);
      continue;
    }
    GlyphInfo nikhahit = g, aa = g;
    nikhahit.codepoint = g.codepoint - 0x0E33 + 0x0E4D;
    setUnicodeProps(nikhahit, buffer);
    aa.codepoint = g.codepoint - 1;
    setUnicodeProps(aa, buffer);
    out.push_back(nikhahit);
    unsigned at = static_cast<unsigned>(out.size()) - 1;
    for (; at > 0 && isAbove(out[at - 1].codepoint); at--) out[at] = out[at - 1];
    out[at] = nikhahit;
    out.push_back(aa);
  }
  buffer.info.swap(out);
  number();
}

void khmerSetupSyllables(Buffer& buffer) {
  using namespace machines;
  setupSyllables(buffer, [&](const unsigned p, const unsigned available, uint8_t* type) {
    return scanSyllable(
        KHMER_CLASSES, KHMER_CLASS_COUNT, KHMER_TRANSITIONS, KHMER_ACCEPT, available,
        [&](const unsigned i) { return buffer.info[p + i].category; }, type);
  });
}

void khmerReorder(const Face& face, const Plan& plan, Buffer& buffer) {
  insertDottedCircles(face, buffer, BROKEN, cat::DOTTEDCIRCLE, NO_REPHA, false, 0);
  if (!buffer.successful) return;
  forEachSyllable(buffer, [&](const unsigned start, const unsigned end) {
    if (buffer.info[start].syllableType() != OTHER) reorderKhmer(plan, buffer, start, end);
  });
}

void myanmarSetupSyllables(Buffer& buffer) {
  using namespace machines;
  setupSyllables(buffer, [&](const unsigned p, const unsigned available, uint8_t* type) {
    return scanSyllable(
        MYANMAR_CLASSES, MYANMAR_CLASS_COUNT, MYANMAR_TRANSITIONS, MYANMAR_ACCEPT, available,
        [&](const unsigned i) { return buffer.info[p + i].category; }, type);
  });
}

void myanmarReorder(const Face& face, Buffer& buffer) {
  insertDottedCircles(face, buffer, BROKEN, cat::DOTTEDCIRCLE, NO_REPHA, false, 0);
  if (!buffer.successful) return;
  forEachSyllable(buffer, [&](const unsigned start, const unsigned end) {
    if (buffer.info[start].syllableType() != OTHER) reorderMyanmar(buffer, start, end);
  });
}

}  // namespace ot
