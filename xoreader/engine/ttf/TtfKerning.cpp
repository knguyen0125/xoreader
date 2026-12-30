// The kerning of a font is some million steps, once: speed before size.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

#include "TtfTables.h"

#include <text/SmallCapsBlock.h>

#include <algorithm>
#include <new>

namespace xo {

namespace {

bool isSmallCap(uint32_t cp) {
  return cp >= smallCapsBlock::PUA_BASE && cp < smallCapsBlock::PUA_BASE + sizeof(smallCapsBlock::kLetters) / sizeof(smallCapsBlock::kLetters[0]);
}
// The small capital of a Latin letter, Vietnamese included.
bool isLatinSmallCap(uint32_t cp) {
  if (!isSmallCap(cp)) return false;
  const uint32_t letter = smallCapsBlock::kLetters[cp - smallCapsBlock::PUA_BASE];
  return letter < 0x250 || letter >= 0x1E00;
}
// The letters of most books.
bool isCommon(uint32_t cp) {
  return cp < 0x180 || (cp >= 0x1A0 && cp <= 0x1B0) || (cp >= 0x1EA0 && cp <= 0x1EF9) || (cp >= 0x2000 && cp <= 0x206F) ||
         (cp >= 0xFB00 && cp <= 0xFB06);
}

struct Hash {
  uint32_t a = 2166136261u, b = 0x9E3779B9u;
  void add(uint32_t v) {
    a = (a ^ v) * 16777619u;
    a ^= a >> 15;
    b = (b ^ v) * 0x85EBCA6Bu;
    b ^= b >> 13;
  }
  bool operator==(const Hash& o) const { return a == o.a && b == o.b; }
};

uint32_t bits(uint32_t n) {
  uint32_t c = 0;
  for (; n != 0; n >>= 1) c += n & 1;
  return c;
}

}  // namespace

int16_t TtfLayoutTables::value(uint32_t at, uint32_t record, uint32_t deviceAt, uint32_t base) {
  const int16_t v = t_.i16(at);
  if (deviceAt == 0 || !changes_.ready()) return v;
  const uint32_t device = t_.u16(record + deviceAt);
  if (device == 0) return v;
  const uint32_t place = base + device;
  if (!known_) known_.reset(new (std::nothrow) Change[kChanges]);
  Change* k = known_ ? &known_[(place * 0x9E3779B1u) >> 22] : nullptr;
  if (k != nullptr && k->at == place) return static_cast<int16_t>(v + k->value);
  // 0x8000: a table of variations.
  const int32_t change = t_.u16(place + 4) == 0x8000 ? changes_.of(t_.u16(place), t_.u16(place + 2)) : 0;
  if (k != nullptr) *k = {place, change};
  return static_cast<int16_t>(v + change);
}

void TtfLayoutTables::markPairs(uint32_t at, uint32_t valueBytes, uint8_t* bits) {
  const auto mark = [&](uint32_t first, uint32_t last) {
    for (uint32_t g = first; g <= last && g <= 0xFFFF; ++g) bits[g / 8] |= static_cast<uint8_t>(1u << (g % 8));
  };
  const uint32_t cover = at + t_.u16(at + 2);
  const bool list = t_.u16(cover) == 1;
  for (uint32_t k = 0, m = t_.u16(cover + 2); k < m && !t_.failed(); ++k) {
    const uint32_t r = cover + 4 + (list ? 2 : 6) * k;
    mark(t_.u16(r), list ? t_.u16(r) : t_.u16(r + 2));
  }
  if (t_.u16(at) == 1) {
    for (uint32_t k = 0, m = t_.u16(at + 8); k < m && !t_.failed(); ++k) {
      const uint32_t set = at + t_.u16(at + 10 + 2 * k);
      for (uint32_t i = 0, pairs = t_.u16(set); i < pairs && !t_.failed(); ++i) {
        const uint16_t g = t_.u16(set + 2 + i * (2 + valueBytes));
        mark(g, g);
      }
    }
    return;
  }
  const uint32_t classes = at + t_.u16(at + 10);  // the right ones; class 0 has no kerning
  if (t_.u16(classes) == 1) {
    for (uint32_t k = 0, first = t_.u16(classes + 2), m = t_.u16(classes + 4); k < m && !t_.failed(); ++k) {
      if (t_.u16(classes + 6 + 2 * k) != 0) mark(first + k, first + k);
    }
  } else {
    for (uint32_t k = 0, m = t_.u16(classes + 2); k < m && !t_.failed(); ++k) {
      const uint32_t r = classes + 4 + 6 * k;
      if (t_.u16(r + 4) != 0) mark(t_.u16(r), t_.u16(r + 2));
    }
  }
}

bool TtfLayoutTables::kerning(std::vector<KernChar>& chars, uint32_t scale16, uint32_t upem,
                              const std::function<bool(const void*, uint32_t)>& put, Kerning* out,
                              const std::function<bool(uint32_t, uint32_t)>& progress, uint8_t* effort, const std::function<size_t()>& room) {
  uint32_t length = 0;
  if (gpos_ != 0) t_.table("GPOS", &length);
  if (length > 700 * 1024 && *effort < kCommon) *effort = kCommon;  // only to read all of it takes too long
  for (; *effort < kNoPairs; ++*effort) {
    if (*effort >= kCommon) {
      const auto unwanted = [&](const KernChar& c) {
        const uint32_t letter = isSmallCap(c.cp) ? smallCapsBlock::kLetters[c.cp - smallCapsBlock::PUA_BASE] : c.cp;
        return *effort == kCommon ? !isCommon(letter) : letter >= 0x100 && !(letter >= 0x2010 && letter <= 0x2026) && !(letter >= 0xFB00 && letter <= 0xFB06);
      };
      chars.erase(std::remove_if(chars.begin(), chars.end(), unwanted), chars.end());
      chars.shrink_to_fit();
    }
    const Pairs result = tryKerning(chars, scale16, upem, put, out, progress, *effort, room);
    known_.reset();
    if (result != Pairs::TooMuch) return result == Pairs::Done;
  }
  *out = {};
  return !t_.failed();
}

TtfLayoutTables::Pairs TtfLayoutTables::tryKerning(std::vector<KernChar>& chars, uint32_t scale16, uint32_t upem,
                                                   const std::function<bool(const void*, uint32_t)>& put, Kerning* out,
                                                   const std::function<bool(uint32_t, uint32_t)>& progress, uint8_t effort, const std::function<size_t()>& room) {
  *out = {};
  // The most reads for this try. Four styles, and the letters before: about 30 s on the X4.
  constexpr uint32_t kMostReads = 6000;
  const uint32_t readsBefore = t_.reads();
  const auto tooSlow = [&](uint32_t done, uint32_t all) {
    const uint32_t reads = t_.reads() - readsBefore;
    return reads > kMostReads || (done >= 48 && done < all && reads > 1500 && static_cast<uint64_t>(reads) * all / done > kMostReads);
  };
  if (gpos_ != 0 && effort < kCommon) {
    std::unique_ptr<uint8_t[]> bits_(new (std::nothrow) uint8_t[8192]());
    if (!bits_) return Pairs::TooMuch;
    bool any = false;
    for (const uint16_t lookup : lookups(true, {"kern"})) {
      uint32_t l = 0;
      for (uint32_t k = 0, m = subtableCount(gpos_, lookup, &l); k < m; ++k) {
        const Subtable s = subtable(true, l, k);
        if (s.type != 2) continue;
        any = true;
        markPairs(s.at, 2 * bits(t_.u16(s.at + 4)) + 2 * bits(t_.u16(s.at + 6)), bits_.get());
        if (tooSlow(0, 1)) return Pairs::TooMuch;
      }
    }
    if (any) {
      chars.erase(std::remove_if(chars.begin(), chars.end(), [&](const KernChar& c) { return (bits_[c.glyph / 8] >> (c.glyph % 8) & 1) == 0; }), chars.end());
      chars.shrink_to_fit();
    }
  }
  const uint32_t n = static_cast<uint32_t>(chars.size());
  // The pair subtables of the feature, by lookup.
  constexpr uint16_t kNot = 0xFFFF;
  struct PairTable {
    uint32_t at, coverage;
    uint16_t lookup, size1, size2, advance, format;
    uint16_t device = 0;  // where the change of the advance is in a value; 0: none
    // Of the right characters (format 2): a byte, or two in a table with more than 255
    // classes (Source Serif 4 has 265).
    std::unique_ptr<uint8_t[]> classes;
    bool wide = false;
    uint32_t classAt(uint32_t i) const { return wide ? classes[i * 2] | static_cast<uint32_t>(classes[i * 2 + 1]) << 8 : classes[i]; }
    // Of the left characters: the place in the coverage (format 1) or the class (format 2); kNot: not covered.
    std::unique_ptr<uint16_t[]> lefts;
    uint16_t row = kNot;                 // format 2: the class whose values are in `values`
    std::vector<int16_t> values;
    uint32_t class1 = 0, class2 = 0;
    uint16_t count1 = 0, count2 = 0;
  };
  // 27 bytes for a letter in the lists below, and 40 KB for the classes of 255 x 255 values.
  if (room && room() < n * 27u + 8u * 255u + 8192u) return Pairs::TooMuch;
  std::vector<PairTable> tables;
  if (gpos_ != 0) {
    for (const uint16_t lookup : lookups(true, {"kern"})) {
      uint32_t l = 0;
      for (uint32_t k = 0, m = subtableCount(gpos_, lookup, &l); k < m; ++k) {  // the memory and the reads are the limit
        const Subtable s = subtable(true, l, k);
        if (s.type != 2) continue;
        const uint16_t f1 = t_.u16(s.at + 4), f2 = t_.u16(s.at + 6);
        PairTable p;
        if (room && room() < n * 30u + 14u * 1024u) return Pairs::TooMuch;
        if (tooSlow(0, 1)) return Pairs::TooMuch;
        p.at = s.at;
        p.coverage = s.at + t_.u16(s.at + 2);
        p.lookup = lookup;
        p.size1 = static_cast<uint16_t>(2 * bits(f1));
        p.size2 = static_cast<uint16_t>(2 * bits(f2));
        p.advance = (f1 & 4) != 0 ? static_cast<uint16_t>(2 * bits(f1 & 3)) : 0xFFFF;  // where the advance is in a value
        p.format = t_.u16(s.at);
        if ((f1 & 0x44) == 0x44 && effort == kExact) p.device = static_cast<uint16_t>(2 * bits(f1 & 0x3F));
        if (p.format == 2) {
          p.class1 = s.at + t_.u16(s.at + 8);
          p.class2 = s.at + t_.u16(s.at + 10);
          p.count1 = t_.u16(s.at + 12);
          p.count2 = t_.u16(s.at + 14);
          p.wide = p.count2 > 255;
          p.classes.reset(new (std::nothrow) uint8_t[p.wide ? n * 2 : n]);
          if (!p.classes) return Pairs::TooMuch;
          for (uint32_t i = 0; i < n; ++i) {
            const uint32_t c = std::min<uint32_t>(classOf(p.class2, chars[i].glyph), p.wide ? 0xFFFF : 255);
            if (p.wide) p.classes[i * 2] = static_cast<uint8_t>(c), p.classes[i * 2 + 1] = static_cast<uint8_t>(c >> 8);
            else p.classes[i] = static_cast<uint8_t>(c);
          }
          if (room && room() < p.count2 * 2u + 8192u) return Pairs::TooMuch;
          p.values.resize(p.count2);
        } else if (p.format != 1) {
          continue;
        }
        p.lefts.reset(new (std::nothrow) uint16_t[n]);
        if (!p.lefts) return Pairs::TooMuch;
        for (uint32_t i = 0; i < n; ++i) {
          const int32_t at = coverage(p.coverage, chars[i].glyph);
          p.lefts[i] = at < 0 ? kNot : static_cast<uint16_t>(at);
          if (at < 0 || p.format == 1) continue;
          const uint16_t c = classOf(p.class1, chars[i].glyph);
          p.lefts[i] = c < p.count1 ? c : kNot;
        }
        tables.push_back(std::move(p));
        // A computer has no `room`: also a damaged font with 65,535 tables must end here.
        if (static_cast<uint64_t>(tables.size()) * (n * 3u + sizeof(PairTable)) > 16u * 1024 * 1024) return Pairs::TooMuch;
      }
    }
  }
  if (t_.failed()) return Pairs::Failed;
  if (n == 0 || (tables.empty() && kern_ == 0)) return Pairs::Done;

  // Characters by glyph, for the lists of pairs.
  std::vector<uint16_t> byGlyph(n);
  for (uint32_t i = 0; i < n; ++i) byGlyph[i] = static_cast<uint16_t>(i);
  std::sort(byGlyph.begin(), byGlyph.end(), [&](uint16_t a, uint16_t b) { return chars[a].glyph < chars[b].glyph; });
  const auto each = [&](uint16_t glyph, const auto& fn) {
    auto at = std::lower_bound(byGlyph.begin(), byGlyph.end(), glyph, [&](uint16_t i, uint16_t g) { return chars[i].glyph < g; });
    for (; at != byGlyph.end() && chars[*at].glyph == glyph; ++at) fn(*at);
  };

  std::vector<int16_t> row(n);
  std::vector<uint8_t> done(n);
  int level = 0, attempt = 0;
  // The values in steps, when a font has more classes than fit: 1/256 and 1/128 of the
  // size are at most 0.06 and 0.11 px at 14 pt, which nobody sees.
  int32_t grain = 1;
  enum : uint8_t { kSmall = 1, kLatinSmall = 2, kCommon = 4, kScaled = 8 };
  std::vector<uint8_t> kinds(n);
  for (uint32_t i = 0; i < n; ++i) {
    kinds[i] = static_cast<uint8_t>((isSmallCap(chars[i].cp) ? kSmall : 0) | (isLatinSmallCap(chars[i].cp) ? kLatinSmall : 0) |
                                    (isCommon(chars[i].cp) ? kCommon : 0) | (chars[i].scaled ? kScaled : 0));
  }
  const auto keep = [&](uint32_t l, uint32_t r) {
    if (((l | r) & kSmall) == 0) return level == 0 || (l & r & kCommon) != 0;
    return attempt == 0 ? (l & r & kSmall) != 0 : attempt < 3 && (l & r & kLatinSmall) != 0;
  };
  // The values of a left character with each right one. In a lookup, the first
  // subtable that knows the pair decides; the values of the lookups add up.
  const auto makeRow = [&](uint32_t l) -> bool {
    const KernChar& left = chars[l];
    const uint32_t kind = kinds[l];
    std::fill(row.begin(), row.end(), 0);
    bool any = false;
    for (size_t k = 0; k < tables.size(); ++k) {
      PairTable& p = tables[k];
      if (k == 0 || tables[k - 1].lookup != p.lookup) std::fill(done.begin(), done.end(), 0);
      const uint16_t index = p.lefts[l];
      if (index == kNot) continue;
      if (p.format == 1) {
        const uint32_t set = p.at + t_.u16(p.at + 10 + 2u * index), size = 2u + p.size1 + p.size2;
        for (uint32_t i = 0, m = t_.u16(set); i < m; ++i) {
          const uint32_t r = set + 2 + i * size;
          const int16_t v = p.advance != 0xFFFF ? value(r + 2 + p.advance, r + 2, p.device, set) : 0;
          each(t_.u16(r), [&](uint16_t c) {
            if (done[c] != 0) return;
            done[c] = 1;
            row[c] = static_cast<int16_t>(row[c] + v);
          });
        }
      } else {
        if (p.row != index) {  // the values of the class once, then only memory
          const uint32_t size = p.size1 + p.size2, from = p.at + 16 + static_cast<uint32_t>(index) * p.count2 * size;
          for (uint32_t c = 0; c < p.count2 && p.advance != 0xFFFF; ++c) p.values[c] = value(from + c * size + p.advance, from + c * size, p.device, p.at);
          p.row = index;
        }
        for (uint32_t c = 0; c < n; ++c) {
          const uint32_t of = p.classAt(c);
          if (done[c] != 0 || of >= p.count2) continue;
          done[c] = 1;
          row[c] = static_cast<int16_t>(row[c] + p.values[of]);
        }
      }
    }
    if (tables.empty()) {  // the old table: pairs, sorted
      const bool apple = t_.u16(kern_) == 1;
      uint32_t at = kern_ + (apple ? 8 : 4);
      const uint32_t count = apple ? t_.u32(kern_ + 4) : t_.u16(kern_ + 2);
      for (uint32_t i = 0; i < count && i < 16; ++i) {
        const uint32_t pairs = at + (apple ? 8 : 6);
        if (t_.u8(at + (apple ? 5 : 4)) == 0) {
          uint32_t lo = 0, hi = t_.u16(pairs);
          const uint32_t end = hi;
          while (lo < hi) {
            const uint32_t mid = (lo + hi) / 2;
            if (t_.u16(pairs + 8 + 6 * mid) < left.glyph) lo = mid + 1;
            else hi = mid;
          }
          for (; lo < end && t_.u16(pairs + 8 + 6 * lo) == left.glyph; ++lo) {
            const int16_t value = t_.i16(pairs + 8 + 6 * lo + 4);
            each(t_.u16(pairs + 8 + 6 * lo + 2), [&](uint16_t c) { row[c] = static_cast<int16_t>(row[c] + value); });
          }
        }
        at += apple ? t_.u32(at) : t_.u16(at + 2);
      }
    }
    const int32_t smallStep = attempt == 2 ? static_cast<int32_t>(upem / 60) : 1;
    for (uint32_t c = 0; c < n; ++c) {
      if (row[c] == 0) continue;
      if (!keep(kind, kinds[c])) {
        row[c] = 0;
        continue;
      }
      int32_t v = row[c];
      if (((kind | kinds[c]) & kScaled) != 0) v = (v * static_cast<int32_t>(scale16) + 0x8000) >> 16;
      const int32_t step = (kind & kSmall) != 0 ? std::max(grain, smallStep) : grain;
      if (step > 1) v = (v >= 0 ? v + step / 2 : v - step / 2) / step * step;
      row[c] = static_cast<int16_t>(v);
      any = any || v != 0;
    }
    return any;
  };

  std::vector<Hash> columns(n);
  std::vector<uint8_t> leftClass(n), rightClass(n);
  std::vector<Hash> hashes;
  std::vector<uint16_t> firstLeft, firstRight;
  // Left characters of the same classes one after the other: the font file is
  // read once, and equal ones need no row of their own.
  std::vector<uint16_t> order(n);
  for (uint32_t i = 0; i < n; ++i) order[i] = static_cast<uint16_t>(i);
  const auto compare = [&](uint16_t a, uint16_t b) -> int {
    for (const PairTable& p : tables) {
      if (p.format == 2 && p.lefts[a] != p.lefts[b]) return p.lefts[a] < p.lefts[b] ? -1 : 1;
    }
    for (const PairTable& p : tables) {
      if (p.format == 1 && p.lefts[a] != p.lefts[b]) return p.lefts[a] < p.lefts[b] ? -1 : 1;
    }
    return kinds[a] != kinds[b] ? (kinds[a] < kinds[b] ? -1 : 1) : 0;
  };
  if (!tables.empty()) std::sort(order.begin(), order.end(), [&](uint16_t a, uint16_t b) { return compare(a, b) < 0; });
  const bool haveSmall = std::any_of(chars.begin(), chars.end(), [](const KernChar& c) { return isSmallCap(c.cp); });
  bool made = false;
  for (level = 0; level < 2 && !made; ++level) {
    for (attempt = haveSmall ? 0 : 3; attempt < 4 && !made;) {
      const auto next = [&] {  // smaller steps first, then fewer letters
        const int32_t fine = std::max<int32_t>(static_cast<int32_t>(upem / 256), 1), rough = std::max<int32_t>(static_cast<int32_t>(upem / 128), 1);
        if (grain < fine) grain = fine;
        else if (grain < rough) grain = rough;
        else ++attempt;
      };
      std::fill(columns.begin(), columns.end(), Hash{});
      std::fill(rightClass.begin(), rightClass.end(), 0);  // 1: has values
      std::fill(leftClass.begin(), leftClass.end(), 0);
      hashes.clear();
      firstLeft.clear();
      firstRight.clear();
      bool fits = true;
      for (uint32_t k = 0; k < n && fits; ++k) {
        const uint32_t i = order[k];
        if ((k & 15) == 0 && !progress(k, n)) return Pairs::Failed;  // the reader does not wait
        if (tooSlow(k, n)) return Pairs::TooMuch;
        if (k > 0 && !tables.empty() && compare(order[k - 1], order[k]) == 0) {
          leftClass[i] = leftClass[order[k - 1]];
          continue;
        }
        if (!makeRow(i)) continue;
        if (t_.failed()) return Pairs::Failed;
        Hash h;
        for (uint32_t c = 0; c < n; ++c) {
          if (row[c] != 0) h.add(c << 16 | static_cast<uint16_t>(row[c]));
        }
        const auto known = std::find(hashes.begin(), hashes.end(), h);
        if (known != hashes.end()) {
          leftClass[i] = static_cast<uint8_t>(known - hashes.begin() + 1);
          continue;
        }
        if (hashes.size() == 255) {
          fits = false;
          break;
        }
        hashes.push_back(h);
        firstLeft.push_back(static_cast<uint16_t>(i));
        leftClass[i] = static_cast<uint8_t>(hashes.size());
        for (uint32_t c = 0; c < n; ++c) {
          columns[c].add(static_cast<uint16_t>(row[c]));
          if (row[c] != 0) rightClass[c] = 1;
        }
      }
      if (!fits) {
        next();
        continue;
      }
      hashes.clear();
      for (uint32_t c = 0; c < n && fits; ++c) {
        if (rightClass[c] == 0) continue;
        const auto known = std::find(hashes.begin(), hashes.end(), columns[c]);
        if (known != hashes.end()) {
          rightClass[c] = static_cast<uint8_t>(known - hashes.begin() + 1);
        } else if (hashes.size() == 255) {
          fits = false;
        } else {
          hashes.push_back(columns[c]);
          firstRight.push_back(static_cast<uint16_t>(c));
          rightClass[c] = static_cast<uint8_t>(hashes.size());
        }
      }
      made = fits;
      if (made) break;  // level, attempt and grain stay for the table below
      next();
    }
    if (made) break;
  }
  if (!made) return t_.failed() ? Pairs::Failed : Pairs::TooMuch;  // too many classes: the next step, with fewer letters

  for (int side = 0; side < 2; ++side) {
    const std::vector<uint8_t>& classes = side == 0 ? leftClass : rightClass;
    uint32_t& count = side == 0 ? out->left : out->right;
    for (uint32_t i = 0; i < n; ++i) {
      if (classes[i] == 0) continue;
      const uint8_t e[3] = {static_cast<uint8_t>(chars[i].cp), static_cast<uint8_t>(chars[i].cp >> 8), classes[i]};
      if (!put(e, 3)) return Pairs::Failed;
      ++count;
    }
  }
  out->leftClasses = static_cast<uint8_t>(firstLeft.size());
  out->rightClasses = static_cast<uint8_t>(firstRight.size());
  std::vector<int16_t> values(firstRight.size());
  for (const uint16_t l : firstLeft) {
    makeRow(l);
    for (size_t r = 0; r < firstRight.size(); ++r) values[r] = row[firstRight[r]];
    if (!put(values.data(), static_cast<uint32_t>(values.size() * 2))) return Pairs::Failed;
  }
  return t_.failed() ? Pairs::Failed : Pairs::Done;
}

}  // namespace xo
