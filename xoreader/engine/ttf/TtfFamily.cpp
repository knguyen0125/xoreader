#include "TtfFamily.h"

#include <OtBuffer.h>
#include <text/CaseMap.h>
#include <text/FigureBlock.h>
#include <text/LetterKinds.h>
#include <text/MonoBlock.h>
#include <text/SmallCapsBlock.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "raster/TtfFace.h"
#include "raster/TtfRasterizer.h"
#include "raster/TtfStemFit.h"

namespace xo {

namespace {

constexpr uint32_t kIndexVersion = 14;
// Raise it when the same font gives other pictures. The books keep their pages.
constexpr uint32_t kImagesVersion = 9;
// Raise it when the same font gives other widths: each book prepares its pages again.
constexpr uint32_t kWidthsVersion = 2;
constexpr uint32_t kSector = 512;
constexpr uint32_t kRecords = kSector / 16;  // in a page of the image file

constexpr uint32_t kSmallCaps = smallCapsBlock::PUA_BASE;
constexpr uint32_t kLetters = sizeof(smallCapsBlock::kLetters) / sizeof(smallCapsBlock::kLetters[0]);
constexpr uint32_t kFigures = freeink::book::figureBlock::OLDSTYLE;
constexpr uint32_t kFiguresEnd = freeink::book::figureBlock::DENOMINATOR + 9;

uint32_t fnv(uint32_t h, const void* data, size_t len) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < len; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}
constexpr uint32_t kFnv = 2166136261u;

void put16(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  put16(p, v);
  put16(p + 2, v >> 16);
}
uint32_t get16(const uint8_t* p) { return p[0] | static_cast<uint32_t>(p[1]) << 8; }
uint32_t get32(const uint8_t* p) { return get16(p) | get16(p + 2) << 16; }

// Private characters that the family makes itself.
bool isPrivate(uint32_t cp) {
  return (cp >= kSmallCaps && cp < kSmallCaps + kLetters) || (cp >= kFigures && cp <= kFiguresEnd) || (cp >= 0xEC00 && cp <= 0xEC5E) ||
         (cp >= freeink::book::kGlyphBase && cp <= freeink::book::kGlyphBase + freeink::book::kMaxShapedGlyph);
}
// Characters that get kerning (fonts/src/core/source.ts).
bool hasKerning(uint32_t cp) {
  if ((cp >= kFigures && cp <= kFiguresEnd) || (cp >= 0xEC00 && cp <= 0xEC5E)) return false;
  if (cp == 0xFB00 || cp == 0xFB03 || cp == 0xFB04) return false;
  return cp < 0x0530 || (cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0x1E00 && cp <= 0x1FFF) || (cp >= 0x2000 && cp <= 0x206F) || (cp >= 0xFB00 && cp <= 0xFB06) ||
         (cp >= 0xE000 && cp <= 0xF8FF);
}

struct Known {
  uint16_t cp;
  uint16_t glyph;
};
uint16_t glyphOf(const std::vector<Known>& known, uint32_t cp) {
  const auto at = std::lower_bound(known.begin(), known.end(), cp, [](const Known& k, uint32_t c) { return k.cp < c; });
  return at != known.end() && at->cp == cp ? at->glyph : 0;
}

// A file that is written from its start to its end.
class Writer {
 public:
  // `large`: writes of 4 KB, when there is memory for them. A write takes 3 ms on
  // the card, also a short one.
  Writer(TtfFile& file, uint32_t at, bool large = false) : file_(file), at_(at) {
    if (large) more_.reset(new (std::nothrow) uint8_t[kLarge]);
    if (more_) buffer_ = more_.get(), size_ = kLarge;
  }
  bool put(const void* data, uint32_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (len > 0) {
      const uint32_t n = std::min<uint32_t>(len, size_ - used_);
      memcpy(buffer_ + used_, p, n);
      used_ += n;
      p += n;
      len -= n;
      if (used_ == size_ && !flush()) return false;
    }
    return ok_;
  }
  bool flush() {
    ok_ = ok_ && (used_ == 0 || file_.writeAt(at_, buffer_, used_));
    at_ += used_;
    used_ = 0;
    return ok_;
  }
  uint32_t at() const { return at_ + used_; }

 private:
  TtfFile& file_;
  uint32_t at_;
  uint32_t used_ = 0;
  bool ok_ = true;
  static constexpr uint32_t kLarge = 4096;
  std::unique_ptr<uint8_t[]> more_;
  uint8_t own_[kSector];
  uint8_t* buffer_ = own_;
  uint32_t size_ = kSector;
};

// The other forms of Chinese characters and marks: for each region those that
// the font names ("locl"), and then those for vertical lines ("vert"). Many
// regions share their forms, so each glyph is in the index once, in the sequence
// of the font. Behind the letters comes, for "locl" of each region and then for
// "vert" of each region, the place of a table (u32, 0: none). A table goes from
// glyph to glyph: for each 64 glyphs the number of its forms before them (u16)
// and a bit for each glyph that has one; then the numbers of the forms (u16),
// from StyleHead::formsFirst.
// A region with many forms has a list instead (kFormList): the number of the form
// for each letter of the index from formsFrom on (u16), 0xFFFF: none. So a letter
// takes one read of the card, and not four.
// Each table is made from one walk through the font: a search for each of 30,000
// characters takes minutes on the card.
constexpr uint32_t kFormList = 1u << 31, kManyForms = 1024;
constexpr const char* kFontLanguages[freeink::book::letterKinds::kRegions - 1] = {"JAN ", "KOR ", "ZHS ", "ZHT ", "ZHH "};
constexpr uint32_t kFormBlocks = 65536 / 64;
class Forms {
 public:
  static constexpr uint32_t kTables = 2 * (freeink::book::letterKinds::kRegions - 1);
  // The glyphs of all forms. False: there are none.
  bool find(TtfPages& font, TtfLayoutTables& tables) {
    bool any = false;
    for (uint32_t t = 0; t < kTables; ++t) {
      const uint32_t r = t % (kTables / 2);
      swaps_[t] = tables.swap(t < kTables / 2 ? "locl" : "vert", kFontLanguages[r], t < kTables / 2);
      any = any || !swaps_[t].empty();
    }
    if (!any) return false;
    from_.assign(8192, 0);
    to_.assign(8192, 0);
    for (uint32_t t = 0; t < kTables; ++t) {
      if (sameAs(t) == t) each(font, t, [&](uint32_t, uint16_t to) { to_[to / 8] |= static_cast<uint8_t>(1u << to % 8); });
    }
    before_.assign(256, 0);
    for (uint32_t k = 0; k < 8192; ++k) {
      if (k % 32 == 0) before_[k / 32] = static_cast<uint16_t>(count_);
      for (uint8_t b = to_[k]; b != 0; b &= static_cast<uint8_t>(b - 1)) ++count_;
    }
    return count_ > 0 && count_ < 0xFFFF && !font.failed();
  }
  // Each glyph of the forms, in their sequence.
  template <typename F>
  bool eachForm(F f) const {
    for (uint32_t g = 0; g < 65536; ++g) {
      if ((to_[g / 8] >> g % 8 & 1) != 0 && !f(static_cast<uint16_t>(g))) return false;
    }
    return true;
  }
  // `out`, `head`: to read the letters again.
  bool write(Writer& w, TtfPages& font, TtfFile& out, uint32_t entriesAt, uint32_t first, uint32_t count, uint32_t* at) {
    uint32_t places[kTables] = {};
    bool ok = true;
    for (uint32_t t = 0; t < kTables && ok; ++t) {
      if (swaps_[t].empty()) continue;
      if (const uint32_t same = sameAs(t); same != t) {
        places[t] = places[same];
        continue;
      }
      std::fill(from_.begin(), from_.end(), static_cast<uint8_t>(0));
      swaps_[t].mark(font, from_.data());
      places[t] = w.at();
      uint32_t many = 0;
      for (const uint8_t bits : from_) {
        for (uint8_t v = bits; v != 0; v &= static_cast<uint8_t>(v - 1)) ++many;
      }
      if (t < kTables / 2 && many >= kManyForms) {
        places[t] |= kFormList;
        ok = w.flush();
        constexpr uint32_t kChunk = 512;  // letters: 2 KB
        std::vector<uint8_t> entries(kChunk * 4);
        for (uint32_t i = 0; i < count && ok; ++i) {
          if (i % kChunk == 0) ok = out.readAt(entriesAt + (first + i) * 4, entries.data(), std::min<uint32_t>(kChunk, count - i) * 4) > 0;
          const uint32_t glyph = get16(&entries[i % kChunk * 4]);
          const uint16_t to = (from_[glyph / 8] >> glyph % 8 & 1) != 0 ? swaps_[t].of(font, static_cast<uint16_t>(glyph)) : 0;
          uint8_t v[2];
          put16(v, to != 0 && to != glyph ? numberOf(to) : 0xFFFF);
          ok = ok && w.put(v, 2);
        }
        continue;
      }
      uint32_t before = 0;
      for (uint32_t b = 0; b < kFormBlocks && ok; ++b) {
        uint8_t block[10];
        put16(block, before);
        memcpy(block + 2, &from_[b * 8], 8);
        for (uint32_t k = 2; k < 10; ++k) {
          for (uint8_t v = block[k]; v != 0; v &= static_cast<uint8_t>(v - 1)) ++before;
        }
        ok = w.put(block, 10);
      }
      each(font, t, [&](uint32_t from, uint16_t to) {
        uint8_t v[2];
        put16(v, to != from ? numberOf(to) : 0xFFFF);
        ok = ok && w.put(v, 2);
      });
    }
    *at = w.at();
    return ok && w.put(places, sizeof(places)) && !font.failed();
  }

 private:
  uint32_t numberOf(uint32_t glyph) const {
    uint32_t number = before_[glyph / 256];
    for (uint32_t k = glyph / 256 * 32; k < glyph / 8; ++k) {
      for (uint8_t v = to_[k]; v != 0; v &= static_cast<uint8_t>(v - 1)) ++number;
    }
    for (uint32_t g = glyph / 8 * 8; g < glyph; ++g) number += to_[g / 8] >> g % 8 & 1;
    return number;
  }
  uint32_t sameAs(uint32_t t) const {  // the first region with the same rules
    for (uint32_t o = t - t % (kTables / 2); o < t; ++o) {
      if (swaps_[o] == swaps_[t]) return o;
    }
    return t;
  }
  // Each glyph with another form, from the first to the last one.
  template <typename F>
  void each(TtfPages& font, uint32_t t, F f) {
    std::fill(from_.begin(), from_.end(), static_cast<uint8_t>(0));
    swaps_[t].mark(font, from_.data());
    for (uint32_t g = 0; g < 65536 && !font.failed(); ++g) {
      if (from_[g / 8] == 0) {
        g |= 7;
        continue;
      }
      if ((from_[g / 8] >> g % 8 & 1) == 0) continue;
      const uint16_t to = swaps_[t].of(font, static_cast<uint16_t>(g));
      f(g, to != 0 ? to : static_cast<uint16_t>(g));
    }
  }
  TtfSwap swaps_[kTables];
  std::vector<uint8_t> from_, to_;  // a bit for each glyph
  std::vector<uint16_t> before_;    // forms before each 256 glyphs
  uint32_t count_ = 0;
};

// The small font that the shaper reads (CPSH in a .cpfont): the layout tables of
// a font, its characters, and the widths of its glyphs at the weight.
class LayoutFont {
 public:
  // False: no such tables, or too large.
  bool measure(TtfPages& font, const TtfPlace& place) {
    count_ = bytes_ = 0;
    const uint32_t maxp = font.table("maxp");
    glyphs_ = maxp != 0 ? font.u16(maxp + 4) : 0;
    uint32_t length = 0;
    const uint32_t gdef = font.table("GDEF", &length);
    const bool changes = place.axes > 0 && length >= 18 && font.u32(gdef) >= 0x00010003 && font.u32(gdef + 14) != 0 &&
                         store_.open(font, gdef + font.u32(gdef + 14), place);
    static constexpr const char* kTags[] = {"CPac", "GDEF", "GPOS", "GSUB", "XOvr", "cmap", "head", "hhea", "hmtx", "maxp"};
    uint64_t sum = 0;
    bool gsub = false;
    for (const char* tag : kTags) {
      Part p{tag, 0, 0};
      if (tag[0] == 'C') {
        p.bytes = 16;
        for (Lookups& l : lookups_) {
          l.open(font, &l == lookups_ ? "GSUB" : "GPOS");
          p.bytes += l.count * 28 + l.subtables * 24;
        }
      } else if (tag[0] == 'X') {
        p.bytes = changes ? 4 + 4 * store_.regions() : 0;
      } else {
        p.from = font.table(tag, &p.bytes);
        if (p.from == 0) p.bytes = 0;
        if (tag[0] == 'h' && tag[1] == 'm') p.bytes = glyphs_ * 4;  // hmtx: one width for each glyph
      }
      if (p.bytes == 0) continue;
      gsub = gsub || tag[1] == 'S';
      parts_[count_++] = p;
      sum += (static_cast<uint64_t>(p.bytes) + 3) & ~3ull;
    }
    sum += 12 + 16 * count_;
    if (sum > kMostShaping && parts_[0].tag[0] == 'C') {  // without the filters: the shaper makes what it needs
      sum -= 16 + ((static_cast<uint64_t>(parts_[0].bytes) + 3) & ~3ull);
      std::copy(parts_ + 1, parts_ + count_, parts_);
      --count_;
    }
    if (glyphs_ == 0 || !gsub || font.failed() || sum > kMostShaping) return false;
    bytes_ = static_cast<uint32_t>(sum);
    return true;
  }
  uint32_t glyphs() const { return glyphs_; }
  uint32_t bytes() const { return bytes_; }

  template <typename Width>
  bool write(Writer& w, TtfPages& font, TtfFile& file, Width width, uint32_t* key) {
    uint32_t hash = kFnv, written = 0;
    const auto put = [&](const void* data, uint32_t len) {
      hash = fnv(hash, data, len);
      written += len;
      return w.put(data, len);
    };
    const auto big = [](uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v >> 24), p[1] = static_cast<uint8_t>(v >> 16), p[2] = static_cast<uint8_t>(v >> 8), p[3] = static_cast<uint8_t>(v); };
    uint8_t buffer[256] = {0, 1, 0, 0, 0, static_cast<uint8_t>(count_)};
    if (!put(buffer, 12)) return false;
    uint32_t at = 12 + 16 * count_;
    for (uint32_t k = 0; k < count_; ++k) {
      memcpy(buffer, parts_[k].tag, 4);
      big(buffer + 4, 0);
      big(buffer + 8, at);
      big(buffer + 12, parts_[k].bytes);
      if (!put(buffer, 16)) return false;
      at += (parts_[k].bytes + 3) & ~3u;
    }
    for (uint32_t k = 0; k < count_; ++k) {
      const Part& p = parts_[k];
      if (p.tag[0] == 'C') {
        big(buffer, 0x00010000);
        big(buffer + 4, lookups_[0].count << 16 | lookups_[1].count);
        big(buffer + 8, lookups_[0].subtables);
        big(buffer + 12, lookups_[1].subtables);
        if (!put(buffer, 16)) return false;
        for (Lookups& l : lookups_) {
          for (uint32_t i = 0; i < l.count; ++i) {
            ot::Digest all;
            for (uint32_t j = 0, n = l.subtablesOf(font, i); j < n; ++j) l.letters(font, i, j, all);
            ot::writeDigest(all, buffer);
            if (!put(buffer, ot::DIGEST_BYTES)) return false;
          }
          for (uint32_t i = 0, first = 0; i < l.count; ++i) {
            big(buffer, first);
            if (!put(buffer, 4)) return false;
            first += l.subtablesOf(font, i);
          }
          for (uint32_t i = 0; i < l.count; ++i) {
            for (uint32_t j = 0, n = l.subtablesOf(font, i); j < n; ++j) {
              ot::Digest one;
              l.letters(font, i, j, one);
              ot::writeDigest(one, buffer);
              if (!put(buffer, ot::DIGEST_BYTES)) return false;
            }
          }
        }
      } else if (p.tag[0] == 'X') {
        big(buffer, 0x00010000 | store_.regions());
        if (!put(buffer, 4)) return false;
        for (uint32_t r = 0; r < store_.regions(); ++r) {
          big(buffer, static_cast<uint32_t>(store_.part(r)));
          if (!put(buffer, 4)) return false;
        }
      } else if (p.tag[1] == 'm' && p.tag[0] == 'h') {
        for (uint32_t glyph = 0; glyph < glyphs_; ++glyph) {
          big(buffer, width(glyph) << 16);
          if (!put(buffer, 4)) return false;
        }
      } else {
        for (uint32_t done = 0; done < p.bytes;) {
          const uint32_t n = std::min<uint32_t>(sizeof(buffer), p.bytes - done);
          if (file.readAt(p.from + done, buffer, n) != static_cast<int32_t>(n)) return false;
          if (p.tag[1] == 'h' && done == 0 && n >= 36) buffer[34] = static_cast<uint8_t>(glyphs_ >> 8), buffer[35] = static_cast<uint8_t>(glyphs_);
          if (!put(buffer, n)) return false;
          done += n;
        }
      }
      memset(buffer, 0, 4);
      if (p.bytes % 4 != 0 && !put(buffer, 4 - p.bytes % 4)) return false;
    }
    *key = hash | 1u;
    return written == bytes_ && !font.failed();
  }

 private:
  struct Part {
    const char* tag;
    uint32_t from, bytes;
  } parts_[10];
  // The filters for the shaper (CPac): which glyphs each lookup and each of its
  // subtables can start with. Otherwise it makes them in the heap (4 to 68 KB).
  struct Lookups {
    uint32_t at = 0, end = 0, list = 0, count = 0, subtables = 0;
    bool gpos = false;
    void open(TtfPages& t, const char* tag) {
      uint32_t length = 0;
      *this = Lookups{};
      gpos = tag[1] == 'P';
      at = t.table(tag, &length);
      end = at + length;
      const uint32_t offset = at != 0 && length >= 10 && t.u16(at) == 1 ? t.u16(at + 8) : 0;
      if (offset == 0 || offset + 2 > length) return;
      list = at + offset;
      count = std::min<uint32_t>(t.u16(list), (end - list - 2) / 2);
      for (uint32_t i = 0; i < count; ++i) subtables += subtablesOf(t, i);
    }
    // Where a part is; 0: outside of the table.
    uint32_t inside(uint32_t from, uint32_t offset) const { return from != 0 && offset != 0 && offset < end - from ? from + offset : 0; }
    uint32_t lookup(TtfPages& t, uint32_t i) const { return inside(list, t.u16(list + 2 + 2 * i)); }
    uint32_t subtablesOf(TtfPages& t, uint32_t i) const {
      const uint32_t l = lookup(t, i);
      return l != 0 && end - l >= 6 ? std::min<uint32_t>(t.u16(l + 4), (end - l - 6) / 2) : 0;
    }
    void letters(TtfPages& t, uint32_t i, uint32_t j, ot::Digest& digest) const {
      const uint32_t l = lookup(t, i);
      uint32_t type = t.u16(l), s = inside(l, t.u16(l + 6 + 2 * j));
      if (s == 0) return;
      if (type == (gpos ? 9u : 7u)) {
        type = t.u16(s + 2);
        s = inside(s, t.u32(s + 4));
        if (s == 0) return;
      }
      const uint32_t format = t.u16(s);
      uint32_t offset = t.u16(s + 2);
      if (type == (gpos ? 7u : 5u) && format == 3) offset = t.u16(s + 6);
      if (type == (gpos ? 8u : 6u) && format == 3) offset = t.u16(s + 4 + 2 * t.u16(s + 2) + 2);  // behind the letters before
      const uint32_t c = inside(s, offset);
      if (c == 0 || end - c < 4) return;
      const uint32_t kind = t.u16(c), n = std::min<uint32_t>(t.u16(c + 2), (end - c - 4) / (kind == 2 ? 6 : 2));
      for (uint32_t k = 0; k < n && kind == 1; ++k) digest.add(t.u16(c + 4 + 2 * k));
      for (uint32_t k = 0; k < n && kind == 2; ++k) digest.addRange(t.u16(c + 4 + 6 * k), t.u16(c + 6 + 6 * k));
    }
  } lookups_[2];
  uint32_t count_ = 0, glyphs_ = 0, bytes_ = 0;
  TtfChanges<TtfPages> store_;
};

ttf::FileSource sourceOf(TtfFile* file) {
  ttf::FileSource s;
  s.size = file->size();
  s.ctx = file;
  s.read = [](void* ctx, uint32_t offset, void* dst, uint32_t len) {
    return static_cast<TtfFile*>(ctx)->readAt(offset, dst, len) == static_cast<int32_t>(len);
  };
  return s;
}

}  // namespace

uint32_t ttfLetters(const std::function<bool(uint32_t at, void* dst, uint32_t len)>& read, uint32_t size, const uint32_t* letters, int count, bool* shapes) {
  ttf::FileSource s;
  s.size = size;
  s.ctx = const_cast<void*>(static_cast<const void*>(&read));
  s.read = [](void* ctx, uint32_t offset, void* dst, uint32_t len) {
    return (*static_cast<const std::function<bool(uint32_t, void*, uint32_t)>*>(ctx))(offset, dst, len);
  };
  std::unique_ptr<ttf::CardFile> card(new (std::nothrow) ttf::CardFile(s));
  if (!card) return 0;
  FontBytes& bytes = card->bytes;
  uint32_t found = 0;
  for (int k = 0; k < count && k < 32; ++k) found |= letters[k] != 0 && ttf::mapsCodepoint(bytes, letters[k]) ? 1u << k : 0u;
  if (shapes != nullptr) {
    uint32_t sum = 0, glyphs = 0;
    bool gsub = false;
    for (uint32_t k = 0, n = std::min<uint32_t>(bytes.u16(4), 64); k < n; ++k) {
      const uint32_t tag = bytes.u32(12 + 16 * k), length = std::min(bytes.u32(12 + 16 * k + 12), size);
      if (tag == 0x6D617870) glyphs = bytes.u16(bytes.u32(12 + 16 * k + 8) + 4);
      gsub = gsub || tag == 0x47535542;
      if (tag == 0x47535542 || tag == 0x47504F53 || tag == 0x47444546 || tag == 0x636D6170) sum += length;
    }
    *shapes = gsub && sum + glyphs * 4 + 1024 <= kMostShaping;
  }
  return bytes.ioError() ? 0 : found;
}

bool TtfFamily::describe(const std::string& fileName, TtfSource* out) {
  TtfName name;
  if (!ttfName(fileName, &name)) return false;
  out->style = name.style;
  out->fallback = name.fallback;
  out->far = name.far();
  return true;
}

TtfFamily::TtfFamily(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Memory& memory, const Weights& weights)
    : storage_(std::move(storage)), sources_(std::move(sources)), memory_(memory), weights_(weights) {
  identity_ = fnv(kFnv, &kIndexVersion, sizeof(kIndexVersion));
  for (const TtfSource& s : sources_) {
    identity_ = fnv(identity_, s.path.data(), s.path.size());
    const uint32_t v[3] = {s.size, s.stamp, static_cast<uint32_t>(s.style | (s.fallback ? 16 : 0) | (s.mono ? 32 : 0))};
    identity_ = fnv(identity_, v, sizeof(v));
  }
}

// One file for each style, then the fallback fonts, at the end the letters for code.
void TtfFamily::order(std::vector<TtfSource>& sources) {
  std::sort(sources.begin(), sources.end(), [](const TtfSource& a, const TtfSource& b) {
    return a.mono != b.mono ? b.mono : a.fallback != b.fallback ? b.fallback : a.style != b.style ? a.style < b.style : a.far != b.far ? a.far < b.far : a.path < b.path;
  });
  for (size_t k = 1; k < sources.size();) {
    if (sources[k].style == sources[k - 1].style && sources[k].fallback == sources[k - 1].fallback && sources[k].mono == sources[k - 1].mono) sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(k));
    else ++k;
  }
  // A family with only italic or only bold files, or with a name that says so
  // ("Noto Sans Old Italic"): the first one is the font for the text.
  if (!sources.empty() && !sources[0].fallback && !sources[0].mono) sources[0].style = 0;
}

// Letters for code are a little lighter than the text beside them.
uint32_t TtfFamily::weightOf(const TtfSource& s, bool bold) const {
  if (!s.mono) return bold ? weights_.bold : weights_.text;
  return bold ? 700 : std::min(std::max(weights_.text - 50, 450), 650);
}

bool TtfFamily::ready(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Weights& weights) {
  order(sources);
  if (sources.empty() || sources[0].fallback || sources[0].mono) return false;
  return TtfFamily(std::move(storage), std::move(sources), Memory{}, weights).readIndex(false);
}

std::shared_ptr<TtfFamily> TtfFamily::open(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Memory& memory,
                                           const Weights& weights, std::string* error) {
  order(sources);
  if (sources.empty() || sources[0].fallback || sources[0].mono) {
    *error = "no TTF or OTF font";
    return nullptr;
  }
  std::shared_ptr<TtfFamily> f(new (std::nothrow) TtfFamily(std::move(storage), std::move(sources), memory, weights));
  if (!f) return nullptr;
  if (!f->readIndex(true)) {
    const uint32_t t0 = memory.clockUs != nullptr ? memory.clockUs() : 0;
    if (!f->makeIndex(error) || !f->readIndex(true)) {
      if (error->empty()) *error = "the index of the font cannot be read";
      return nullptr;
    }
    f->memory_.block = nullptr;  // it was lent for the index only
    f->stats_.indexMs = memory.clockUs != nullptr ? std::max<uint32_t>(1, (memory.clockUs() - t0) / 1000) : 1;
  }
  return f;
}

// --- The index ---------------------------------------------------------------

std::string TtfFamily::fileName(const char* name) const {
  if (head_.most <= head_.least) return name;
  return "w" + std::to_string(weights_.text) + "_" + std::to_string(weights_.bold) + "_" + name;
}

uint32_t TtfFamily::widths() const { return identity_ ^ (head_.most > head_.least ? (weights_.text | static_cast<uint32_t>(weights_.bold) << 16) * 0x01000193u : 0) ^ kWidthsVersion * 0x9E3779B1u; }
uint32_t TtfFamily::images() const { return widths() ^ kImagesVersion * 0x85EBCA6Bu; }

// index.bin is the index of a font with a fixed weight. For a variable font it
// has only the header, and each weight has an index of its own.
bool TtfFamily::readIndex(bool whole) {
  if (!readIndex("index.bin", whole)) return false;
  if (head_.most <= head_.least) return true;
  weights_.text = std::min(std::max(weights_.text, head_.least), head_.most);
  weights_.bold = std::min(std::max(weights_.bold, head_.least), head_.most);
  return readIndex(fileName("index.bin"), whole) && head_.weights == weights_;
}

bool TtfFamily::readIndex(const std::string& name, bool whole) {
  index_ = storage_->open(name, false);
  if (!index_) return false;
  const uint32_t size = index_->size();
  bool ok = index_->readAt(0, &head_, sizeof(head_)) == static_cast<int32_t>(sizeof(head_)) && memcmp(head_.magic, "XOTI", 4) == 0 &&
            head_.version == kIndexVersion && head_.identity == identity_ && head_.bytes == size &&
            head_.hash == fnv(kFnv, &head_, offsetof(IndexHead, hash));
  for (uint32_t s = 0; s < kStyles && ok && whole; ++s) {
    const StyleHead& h = head_.styles[s];
    runs_[s].clear();
    uint8_t range[12], origin[64];
    for (uint32_t k = 0; k < h.ranges && ok; ++k) {
      if (k % sizeof(origin) == 0) {
        const uint32_t n = std::min<uint32_t>(sizeof(origin), h.ranges - k);
        ok = index_->readAt(h.originAt + k, origin, n) == static_cast<int32_t>(n);
      }
      const uint8_t o = origin[k % sizeof(origin)];
      const Run run = Run::of(0, o);
      if (!ok || (!runs_[s].empty() && runs_[s].back().source == run.source && runs_[s].back().scaled == run.scaled && runs_[s].back().upright == run.upright)) continue;
      ok = index_->readAt(h.rangesAt + k * 12, range, 12) == 12 && (o & 0x0F) < h.sources;
      runs_[s].push_back(Run::of(get32(range + 8), o));
    }
    ok = ok && (h.sources == 0 || !runs_[s].empty());
    same_[s].assign(ok && h.sources > 0 ? (h.glyphs + kSame * 8 - 1) / (kSame * 8) : 0, 0);
    if (!same_[s].empty()) {
      const auto n = static_cast<uint32_t>(same_[s].size());
      ok = index_->readAt(h.sameAt, same_[s].data(), n) == static_cast<int32_t>(n);
    }
  }
  ok = ok && (head_.styles[0].sources > 0 || head_.most > head_.least);
  if (!ok) index_.reset();
  return ok;
}

bool TtfFamily::makeIndex(std::string* error) {
  effort_ = 0;
  index_.reset();
  std::unique_ptr<TtfFile> out = storage_->open("index.tmp", true);
  if (!out) {
    *error = "the index of the font cannot be written";
    return false;
  }
  IndexHead h{};
  memcpy(h.magic, "XOTI", 4);
  h.version = kIndexVersion;
  h.identity = identity_;
  // Which weights does the regular font have?
  {
    const std::unique_ptr<TtfFile> regular = storage_->openFont(sources_[0].path);
    TtfPages pages;
    if (regular && pages.open(regular.get(), 8)) {
      const TtfPlace place = ttfPlace(pages, pages.table("fvar"), pages.table("avar"), weights_.text);
      if (place.axes > 0 && place.most > place.least && pages.table("gvar") != 0) {
        h.least = place.least;
        h.most = place.most;
        weights_.text = std::min(std::max(weights_.text, h.least), h.most);
        weights_.bold = std::min(std::max(weights_.bold, h.least), h.most);
      }
    }
    h.weights = weights_;
  }
  head_ = h;
  uint32_t at = kSector;
  static_assert(sizeof(IndexHead) <= kSector, "the header is one sector");
  uint8_t zero[kSector] = {};
  bool ok = out->writeAt(0, zero, sizeof(zero));
  for (uint32_t s = 0; s < kStyles && ok; ++s) {
    storage_->progress(s * 25);
    ok = makeStyle(*out, &at, s, h.styles, error);
  }
  memcpy(h.upem, head_.upem, sizeof(h.upem));
  h.bytes = at;
  h.hash = fnv(kFnv, &h, offsetof(IndexHead, hash));
  ok = ok && out->sync() && out->writeAt(0, &h, sizeof(h)) && out->sync();
  out.reset();
  head_.least = h.least;
  head_.most = h.most;
  if (ok) ok = storage_->rename("index.tmp", fileName("index.bin"));
  if (ok && h.most > h.least) {
    IndexHead only = h;
    memset(only.styles, 0, sizeof(only.styles));
    only.bytes = kSector;
    only.hash = fnv(kFnv, &only, offsetof(IndexHead, hash));
    out = storage_->open("index.tmp", true);
    memset(zero, 0, sizeof(zero));
    memcpy(zero, &only, sizeof(only));
    ok = out && out->writeAt(0, zero, sizeof(zero)) && out->sync();
    out.reset();
    ok = ok && storage_->rename("index.tmp", "index.bin");
  }
  if (!ok && error->empty()) *error = "the index of the font cannot be written";
  storage_->progress(100);
  return ok;
}

bool TtfFamily::makeStyle(TtfFile& out, uint32_t* at, uint32_t style, StyleHead* ready, std::string* error) {
  StyleHead* head = &ready[style];
  // The font of the style, then its fallback fonts. Bold and italic that have
  // no file are made from another style.
  const auto find = [&](uint32_t wanted, bool fallback) -> int {
    for (size_t k = 0; k < sources_.size(); ++k) {
      if (sources_[k].style == wanted && sources_[k].fallback == fallback && !sources_[k].mono) return static_cast<int>(k);
    }
    return -1;
  };
  *head = StyleHead{};
  for (const bool fallback : {false, true}) {
    // The nearest style: itself, then the same slope, then the same weight, then regular.
    const uint32_t order[4] = {style, style & 2, style & 1, 0};
    for (const uint32_t from : order) {
      const int k = find(from, fallback);
      if (k < 0) continue;
      head->file[head->sources] = static_cast<uint8_t>(k);
      head->made[head->sources++] = static_cast<uint8_t>(style & ~from & 3);
      break;
    }
  }
  if (head->sources == 0) {
    *error = "the family has no regular font";
    return false;
  }
  for (size_t k = 0; k < sources_.size(); ++k) {
    if (!sources_[k].mono) continue;
    head->file[head->sources] = static_cast<uint8_t>(k);
    head->made[head->sources++] = static_cast<uint8_t>(style & 1);  // code in italic is upright
    break;
  }

  // A made style has the letters and the kerning of the one it is made from.
  for (uint32_t k = 0; k < style; ++k) {
    const StyleHead& other = ready[k];
    if (other.sources != head->sources || memcmp(other.file, head->file, sizeof(head->file)) != 0) continue;
    // A bold that a variable font draws itself has other widths.
    bool variable = false;
    for (uint32_t i = 0; i < other.sources; ++i) variable = variable || other.weight[i] != 0;
    if (variable && ((k ^ style) & 1) != 0) continue;
    // Bold drawn by the font itself: the other style knows (its slope is the same or made).
    uint8_t made[kSourcesOfStyle];
    for (uint32_t i = 0; i < kSourcesOfStyle; ++i) made[i] = static_cast<uint8_t>(other.weight[i] != 0 && (other.made[i] & 1) == 0 ? head->made[i] & ~1u : head->made[i]);
    *head = other;
    memcpy(head->made, made, sizeof(made));
    return true;
  }

  struct Open {
    std::unique_ptr<TtfFile> file;
    TtfPages pages;
    std::unique_ptr<TtfCharacters> characters;
    uint32_t hmtx = 0, metrics = 0;
    TtfPlace place;
    TtfChanges<TtfPages> widths;
    uint32_t widthMap = 0;
    // The width of a glyph in font units, at the weight.
    uint32_t width(uint16_t glyph) {
      const uint32_t w = pages.u16(hmtx + 4u * std::min<uint32_t>(glyph, metrics - 1));
      if (!widths.ready()) return w;
      uint32_t outer = 0, inner = glyph;
      if (widthMap != 0) {
        const uint32_t format = pages.u8(widthMap), entry = pages.u8(widthMap + 1);
        const uint32_t count = format == 0 ? pages.u16(widthMap + 2) : pages.u32(widthMap + 2), size = ((entry >> 4) & 3) + 1;
        if (count == 0) return w;
        uint32_t at = widthMap + (format == 0 ? 4 : 6) + std::min<uint32_t>(glyph, count - 1) * size, v = 0;
        for (uint32_t k = 0; k < size; ++k) v = v << 8 | pages.u8(at++);
        outer = v >> ((entry & 15) + 1);
        inner = v & ((1u << ((entry & 15) + 1)) - 1);
      }
      return static_cast<uint32_t>(std::max<int32_t>(0, static_cast<int32_t>(w) + widths.of(outer, inner)));
    }
    TtfSwap exchange;  // letters that the font exchanges at its weight
    uint16_t exchanged(uint16_t g) {
      const uint16_t to = exchange.empty() ? 0 : exchange.of(pages, g);
      return to != 0 ? to : g;
    }
    uint32_t cp = 0;
    uint16_t glyph = 0;
    bool more = false, mono = false;
    void read() {
      do more = characters->next(&cp, &glyph);
      while (more && (mono ? cp < 0x20 || cp > 0x7E : isPrivate(cp)));
      if (more) glyph = exchanged(glyph);
      if (mono) cp += freeink::book::monoBlock::BASE - 0x20;
    }
  };
  std::vector<std::unique_ptr<Open>> fonts;
  for (uint32_t k = 0; k < head->sources; ++k) {
    std::unique_ptr<Open> o(new (std::nothrow) Open);
    if (!o) return false;
    o->file = storage_->openFont(sources_[head->file[k]].path);
    if (!o->file) {
      *error = "cannot open " + sources_[head->file[k]].path;
      return false;
    }
    if (k == 0) {  // its line height, capitals and units, as FreeType has them
      std::unique_ptr<ttf::CardFace> face(new (std::nothrow) ttf::CardFace(sourceOf(o->file.get())));
      if (!face || ttf::parseFace(face->file.bytes, &face->face) != ttf::FaceStatus::Ok) {
        *error = sources_[head->file[k]].path + " is not a font that can be drawn";
        return false;
      }
      head->ascender = face->face.ascender;
      head->descender = face->face.descender;
      head->height = face->face.height;
      head->capHeight = static_cast<uint16_t>(std::max<int>(0, face->face.capHeight));
    }
    // The kerning tables of a Latin font have 70 to 200 KB: as many pages as fit.
    uint32_t pages = 1024;
    uint8_t* block = nullptr;
    o->mono = sources_[head->file[k]].mono;
    if (k > 0) {
      pages = o->mono ? 8 : 24;
    } else if (memory_.largest != nullptr) {
      // The lists of makeStyle and of the kerning need up to 80 KB, the largest
      // one 13 KB (Noto Serif). With 32 KB of pages each part is read about once.
      const size_t left = memory_.left(), largest = memory_.largest();
      const bool lent = memory_.block != nullptr && memory_.blockBytes >= 32 * 1024;
      if (left < (lent ? 96u : 104u) * 1024 || largest < (lent ? 20u : 44u) * 1024) {
        *error = "not enough memory for the index of the font";
        return false;
      }
      // A variable font has more to read, so it gets what is left.
      const size_t room = std::min({std::max<size_t>(left, 124 * 1024) - 92 * 1024, largest / 2, static_cast<size_t>(52 * 1024)});
      pages = static_cast<uint32_t>(room / 514);
      if (lent) {
        block = memory_.block;
        pages = memory_.blockBytes / TtfPages::kPage;
      }
    }
    if (!o->pages.open(o->file.get(), pages, block)) {
      *error = sources_[head->file[k]].path + " is not a TTF or OTF font";
      return false;
    }
    o->hmtx = o->pages.table("hmtx");
    const uint32_t hhea = o->pages.table("hhea"), headTable = o->pages.table("head");
    if (o->hmtx == 0 || hhea == 0 || headTable == 0) return false;
    o->metrics = std::max<uint32_t>(1, o->pages.u16(hhea + 34));
    head_.upem[head->file[k]] = o->pages.u16(headTable + 18);
    if (head_.upem[head->file[k]] < 16) return false;
    // A variable font makes its bold itself: that is better than a thickened regular.
    const bool bold = (style & 1) != 0 && ((head->made[k] & 1) != 0 || (sources_[head->file[k]].style & 1) != 0);
    const uint32_t weight = weightOf(sources_[head->file[k]], bold);
    if (o->pages.table("gvar") != 0) o->place = ttfPlace(o->pages, o->pages.table("fvar"), o->pages.table("avar"), weight);
    if (o->place.axes > 0) {
      head->weight[k] = static_cast<uint16_t>(std::min<uint32_t>(std::max<uint32_t>(weight, o->place.least), o->place.most));
      if (o->place.most >= 600) head->made[k] &= static_cast<uint8_t>(~1u);
      if (const uint32_t hvar = o->pages.table("HVAR")) {
        const uint32_t map = o->pages.u32(hvar + 8);
        o->widthMap = map != 0 ? hvar + map : 0;
        o->widths.open(o->pages, hvar + o->pages.u32(hvar + 4), o->place);
      }
    }
    o->exchange = TtfLayoutTables(o->pages).exchanged(o->place);
    fonts.push_back(std::move(o));
  }

  // Small capitals, figures and ligatures have private characters.
  struct Extra {
    uint32_t cp;
    uint16_t glyph;
    bool scaled;
  };
  TtfPages& own = fonts[0]->pages;
  TtfLayoutTables tables(own);
  tables.setPlace(fonts[0]->place);
  std::vector<Known> known;
  std::vector<Extra> extras;
  {
    TtfCharacters all(own);
    uint32_t cp;
    uint16_t glyph;
    const auto wanted = [](uint32_t c) { return !isPrivate(c) && (c < 0x530 || (c >= 0x590 && c < 0x600) || (c >= 0x1E00 && c < 0x2070) || (c >= 0xFB00 && c <= 0xFB06)); };
    size_t count = 0;
    while (all.next(&cp, &glyph)) count += wanted(cp) ? 1 : 0;
    known.reserve(count);
    TtfCharacters again(own);
    while (again.next(&cp, &glyph)) {
      if (wanted(cp) && (known.empty() || known.back().cp < cp) && known.size() < count) known.push_back({static_cast<uint16_t>(cp), fonts[0]->exchanged(glyph)});
    }
  }
  const std::vector<TtfLayoutTables::Ligature> ligatures = tables.ligatures(tables.lookups(false, {"liga", "rlig"}));
  {
    // The height of a glyph in font units, from the TrueType outline.
    const uint32_t loca = own.table("loca"), glyf = own.table("glyf"), longLoca = own.u16(own.table("head") + 50);
    const auto top = [&](uint16_t glyph) -> int32_t {
      if (loca == 0 || glyf == 0) return 0;
      const uint32_t from = longLoca != 0 ? own.u32(loca + glyph * 4u) : own.u16(loca + glyph * 2u) * 2u;
      return own.i16(glyf + from + 8);
    };
    const std::vector<uint16_t> smcp = tables.lookups(false, {"smcp"});
    std::vector<uint16_t> tops;
    for (uint32_t i = 0; i < kLetters; ++i) {
      const uint32_t letter = smallCapsBlock::kLetters[i];
      const uint16_t lower = glyphOf(known, letter);
      if (lower == 0) continue;
      const uint16_t capital = glyphOf(known, freeink::book::caseMap::toUpper(letter));
      const uint16_t small = tables.single(smcp, lower);
      if (small != 0) {
        extras.push_back({kSmallCaps + i, small, false});
        const int32_t a = letter < 0x80 && capital != 0 ? top(small) : 0, b = a > 0 ? top(capital) : 0;
        if (a > 0 && b > 0) tops.push_back(static_cast<uint16_t>(std::min<int32_t>(a * 16384 / b, 16384)));
      } else if (capital != 0 && capital != lower) {
        extras.push_back({kSmallCaps + i, capital, true});
      }
    }
    std::sort(tops.begin(), tops.end());
    head->smallScale = tops.empty() ? 13107 : tops[tops.size() / 2];  // 0.8
    if (!extras.empty()) head->flags |= smallCapsBlock::HEADER_FLAG;
    const size_t before = extras.size();
    static constexpr const char* kFeatures[3] = {"onum", "numr", "dnom"};
    for (uint32_t f = 0; f < 3; ++f) {
      const std::vector<uint16_t> lookups = tables.lookups(false, {kFeatures[f]});
      for (uint32_t digit = 0; digit < 10 && !lookups.empty(); ++digit) {
        const uint16_t normal = glyphOf(known, '0' + digit), to = normal != 0 ? tables.single(lookups, normal) : 0;
        if (to != 0) extras.push_back({kFigures + f * 16 + digit, to, false});
      }
    }
    if (extras.size() > before) head->flags |= freeink::book::figureBlock::HEADER_FLAG;
    static constexpr struct {
      uint16_t cp;
      char letters[4];
    } kLigatures[] = {{0xFB00, "ff"}, {0xFB03, "ffi"}, {0xFB04, "ffl"}};
    for (const auto& l : kLigatures) {
      if (glyphOf(known, l.cp) != 0) continue;
      const size_t count = strlen(l.letters);
      for (const auto& lig : ligatures) {
        bool same = lig.count == count;
        for (size_t k = 0; same && k < count; ++k) same = lig.parts[k] == glyphOf(known, static_cast<uint8_t>(l.letters[k]));
        if (!same) continue;
        extras.push_back({l.cp, lig.glyph, false});
        break;
      }
    }
  }

  // All characters in ascending order, from the first source that has them.
  Writer w(out, *at, true);
  head->entriesAt = w.at();
  struct Range {
    uint32_t first, last, index;
    uint8_t origin;
  };
  std::vector<Range> ranges;
  std::vector<TtfLayoutTables::KernChar> kern;
  kern.reserve(static_cast<size_t>(std::count_if(known.begin(), known.end(), [](const Known& k) { return hasKerning(k.cp); })) + extras.size() + 8);
  for (auto& o : fonts) {
    o->characters.reset(new (std::nothrow) TtfCharacters(o->pages));
    if (!o->characters) return false;
    o->read();
  }
  std::vector<uint8_t> same;
  const uint32_t em = head_.upem[head->file[0]];
  const auto noteWidth = [&](uint32_t width, bool main) {  // of glyph head->glyphs
    const uint32_t block = head->glyphs / kSame;
    if (head->glyphs % (kSame * 8) == 0) same.push_back(0);
    if (head->glyphs % kSame == 0) same[block / 8] |= static_cast<uint8_t>(1u << block % 8);
    if (!main || width != em) same[block / 8] &= static_cast<uint8_t>(~(1u << block % 8));
  };
  uint32_t formsFrom = 0, formsEnd = 0;  // the letters that can have another form
  LayoutFont layoutFont;
  uint32_t shaped = 0;  // the sources with letters that need the shaper
  size_t e = 0;
  for (;;) {
    uint32_t cp = e < extras.size() ? extras[e].cp : UINT32_MAX;
    for (auto& o : fonts) {
      if (o->more) cp = std::min(cp, o->cp);
    }
    if (cp == UINT32_MAX) break;
    int from = -1;
    uint16_t glyph = 0;
    bool scaled = false;
    for (size_t k = 0; k < fonts.size(); ++k) {
      Open& o = *fonts[k];
      if (!o.more || o.cp != cp) continue;
      if (from < 0) from = static_cast<int>(k), glyph = o.glyph;
      while (o.more && o.cp <= cp) o.read();
    }
    if (e < extras.size() && extras[e].cp == cp) {
      if (from != 0) from = 0, glyph = extras[e].glyph, scaled = extras[e].scaled;
      ++e;
    }
    for (int script = 0; script < freeink::book::indicText::kScripts; ++script) shaped |= cp == freeink::book::letterKinds::probe(script) ? 1u << from : 0u;
    Open& o = *fonts[static_cast<size_t>(from)];
    uint8_t entry[4];
    put16(entry, glyph);
    put16(entry + 2, o.width(glyph));
    // A CJK font has thousands of small gaps, and each part of the list of
    // characters takes 8 bytes of memory: the missing ones get the sign of the
    // font for a missing letter (glyph 0).
    if (cp >= 0x2E80 && from == 0 && !ranges.empty() && ranges.back().origin == 0 && ranges.back().last >= 0x2E80 &&
        cp > ranges.back().last + 1 && cp - ranges.back().last <= 256) {
      uint8_t missing[4];
      put16(missing, 0);
      put16(missing + 2, o.width(0));
      for (; ranges.back().last + 1 < cp; ++ranges.back().last, ++head->glyphs) {
        noteWidth(get16(missing + 2), true);
        if (!w.put(missing, 4)) return false;
      }
    }
    if (!w.put(entry, 4)) return false;
    noteWidth(get16(entry + 2), from == 0 && !scaled);
    if (from == 0 && !scaled && freeink::book::letterKinds::hasForms(cp)) {
      if (formsEnd == 0) formsFrom = head->glyphs;
      formsEnd = head->glyphs + 1;
    }
    const uint8_t origin = static_cast<uint8_t>(from | (scaled ? 0x80 : 0));
    if (!ranges.empty() && ranges.back().last + 1 == cp && ranges.back().origin == origin) {
      ranges.back().last = cp;
    } else {
      if (ranges.size() >= 0xFFFF) return false;
      ranges.push_back({cp, cp, head->glyphs, origin});
    }
    ++head->glyphs;
    if (from == 0 && cp <= 0xFFFF && hasKerning(cp) && kern.size() < kern.capacity()) kern.push_back({static_cast<uint16_t>(cp), glyph, scaled});
    if (o.pages.failed()) return false;
    if (head->glyphs % 512 == 0 && memory_.stop != nullptr && memory_.stop()) {
      *error = "stopped";
      return false;
    }
  }
  if (head->glyphs == 0) return false;
  // The glyphs of the shaper have a number and no character.
  size_t shapes = 0;
  while (shapes < fonts.size() && (shaped >> shapes & 1) == 0) ++shapes;
  if (shapes < fonts.size() && layoutFont.measure(fonts[shapes]->pages, fonts[shapes]->place)) {
    Open& o = *fonts[shapes];
    const uint32_t count = std::min<uint32_t>(layoutFont.glyphs(), freeink::book::kMaxShapedGlyph + 1u);
    ranges.push_back({freeink::book::kGlyphBase, freeink::book::kGlyphBase + count - 1, head->glyphs, static_cast<uint8_t>(shapes | 0x40)});
    for (uint32_t glyph = 0; glyph < count; ++glyph, ++head->glyphs) {
      uint8_t entry[4];
      put16(entry, glyph);
      put16(entry + 2, o.width(static_cast<uint16_t>(glyph)));
      noteWidth(get16(entry + 2), false);
      if (!w.put(entry, 4)) return false;
    }
    if (o.pages.failed()) return false;
  }
  Forms forms;
  const bool hasForms = forms.find(own, tables);
  if (own.failed()) return false;
  if (hasForms) {
    head->formsFirst = head->glyphs;
    const bool ok = forms.eachForm([&](uint16_t glyph) {
      uint8_t entry[4];
      put16(entry, glyph);
      put16(entry + 2, fonts[0]->width(glyph));
      noteWidth(get16(entry + 2), true);
      ++head->glyphs;
      return w.put(entry, 4);
    });
    if (!ok) return false;
  }
  head->ranges = static_cast<uint16_t>(ranges.size());
  head->rangesAt = w.at();
  for (const Range& r : ranges) {
    if (!w.put(&r, 12)) return false;
  }
  head->originAt = w.at();
  for (const Range& r : ranges) {
    if (!w.put(&r.origin, 1)) return false;
  }
  std::vector<Range>().swap(ranges);
  head->sameAt = w.at();
  if (!w.put(same.data(), static_cast<uint32_t>(same.size()))) return false;
  if (hasForms) {
    head->formsFrom = formsFrom;
    head->formsLetters = formsEnd > formsFrom ? formsEnd - formsFrom : 0;
    if (!forms.write(w, own, out, head->entriesAt, formsFrom, head->formsLetters, &head->formsAt)) return false;
  }
  if (layoutFont.bytes() > 0) {
    Open& o = *fonts[shapes];
    head->shapingAt = w.at();
    head->shapingBytes = layoutFont.bytes();
    if (!layoutFont.write(w, o.pages, *o.file, [&o](uint32_t glyph) { return o.width(static_cast<uint16_t>(glyph)); }, &head->shapingKey)) return false;
  }
  fonts.resize(1);

  // Ligatures as pairs of characters, as in a .cpfont: "ffi" is "ff" and "i".
  head->ligaturesAt = w.at();
  {
    struct Rule {
      uint16_t parts[4];
      uint8_t count;
      uint16_t to;
    };
    std::vector<Rule> rules;
    const auto characterOf = [&](uint16_t glyph) -> uint16_t {
      uint16_t found = 0;
      for (const Known& k : known) found = k.glyph == glyph ? k.cp : found;
      for (const Extra& x : extras) found = x.glyph == glyph && !x.scaled ? static_cast<uint16_t>(x.cp) : found;
      return found;
    };
    for (const auto& lig : ligatures) {
      Rule r{{}, lig.count, characterOf(lig.glyph)};
      bool all = r.to != 0;
      for (uint32_t k = 0; k < lig.count && all; ++k) all = (r.parts[k] = characterOf(lig.parts[k])) != 0;
      if (!all) continue;
      const auto same = std::find_if(rules.begin(), rules.end(), [&](const Rule& o) { return o.count == r.count && memcmp(o.parts, r.parts, sizeof(r.parts)) == 0; });
      if (same != rules.end()) *same = r;
      else rules.push_back(r);
    }
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    for (const Rule& r : rules) {
      uint32_t left = r.parts[0];
      if (r.count > 2) {
        left = 0;
        for (const Rule& o : rules) {
          if (o.count == r.count - 1 && memcmp(o.parts, r.parts, o.count * 2u) == 0) left = o.to;
        }
      }
      if (left != 0) pairs.push_back({left << 16 | r.parts[r.count - 1], r.to});
    }
    std::sort(pairs.begin(), pairs.end());
    if (pairs.size() > 255) pairs.resize(255);
    for (const auto& p : pairs) {
      uint8_t b[8];
      put32(b, p.first);
      put32(b + 4, p.second);
      if (!w.put(b, 8)) return false;
    }
    head->ligatures = static_cast<uint8_t>(pairs.size());
  }
  std::vector<Known>().swap(known);
  std::vector<Extra>().swap(extras);

  head->leftAt = w.at();
  TtfLayoutTables::Kerning k;
  const uint32_t percent = style * 25;
  if (!tables.kerning(kern, static_cast<uint32_t>(head->smallScale) * 4, head_.upem[head->file[0]],
                      [&](const void* data, uint32_t len) { return w.put(data, len); }, &k,
                      [&](uint32_t done, uint32_t all) {
                        storage_->progress(percent + done * 25 / std::max<uint32_t>(all, 1));
                        return memory_.stop == nullptr || !memory_.stop();
                      },
                      &effort_, memory_.left == nullptr ? std::function<size_t()>() : [this]() -> size_t {
                        // Half of the largest piece can be lost to small ones; 12 KB stay for the card and the log.
                        const size_t left = memory_.left(), largest = memory_.largest != nullptr ? memory_.largest() : left;
                        return std::min(left > 12 * 1024 ? left - 12 * 1024 : 0, largest * 3);
                      })) {
    *error = "the kerning of " + sources_[head->file[0]].path + " cannot be read";
    return false;
  }
  head->left = static_cast<uint16_t>(k.left);
  head->right = static_cast<uint16_t>(k.right);
  head->leftClasses = k.leftClasses;
  head->rightClasses = k.rightClasses;
  head->rightAt = head->leftAt + k.left * 3;
  head->matrixAt = head->rightAt + k.right * 3;
  if (!w.flush()) return false;
  *at = w.at();
  fonts.clear();
  measureStops(head);
  return true;
}

// --- Numbers of a size -------------------------------------------------------

uint32_t TtfFamily::ppem(const StyleHead& s, int pt, bool scaled) const {
  if (!scaled) return ppemOf(pt);
  const uint32_t size64 = (static_cast<uint32_t>(pt) * 64 * s.smallScale + 8192) >> 14;
  return (size64 * 150 + 36) / 72;
}

int32_t TtfFamily::form(uint32_t style, uint32_t index, uint32_t region, bool upright) {
  if (head_.styles[style].formsAt == 0 || index > 0xFFFFFF) return -1;
  if (!knownForms_ && (memory_.left == nullptr || memory_.left() > 48 * 1024)) knownForms_.reset(new (std::nothrow) KnownForm[kKnownForms]);
  if (!knownForms_) return findForm(style, index, region, upright);
  const uint32_t key = (index << 8 | style << 5 | region << 2 | (upright ? 2u : 0u)) + 1;
  KnownForm& k = knownForms_[(key * 0x9E3779B1u) >> 23];
  if (k.key != key) {
    k.index = findForm(style, index, region, upright);
    k.key = key;
  }
  return k.index;
}

int32_t TtfFamily::findForm(uint32_t style, uint32_t index, uint32_t region, bool upright) {
  using namespace freeink::book::letterKinds;
  const StyleHead& h = head_.styles[style];
  if (h.formsAt == 0 || region >= kRegions || index >= h.formsFirst || runOf(style, index).source != 0) return -1;
  if (upright && region == kNoRegion) region = kMainland;
  if (region == kNoRegion) return -1;
  uint8_t part[10];
  uint32_t glyph = UINT32_MAX;  // not known yet
  int32_t found = -1;
  for (uint32_t vertical = 0; vertical <= (upright ? 1u : 0u); ++vertical) {
    if (formsOf_ != &h || formsRegion_ != region) {
      if (index_->readAt(h.formsAt + (region - 1) * 4, part, 4) != 4 || index_->readAt(h.formsAt + (kRegions - 1u + region - 1) * 4, part + 4, 4) != 4) return -1;
      formsTable_[0] = get32(part);
      formsTable_[1] = get32(part + 4);
      formsOf_ = &h;
      formsRegion_ = region;
    }
    const uint32_t at = formsTable_[vertical];
    if (at == 0) continue;
    if ((at & kFormList) != 0) {
      if (index < h.formsFrom || index - h.formsFrom >= h.formsLetters) continue;
      if (index_->readAt((at & ~kFormList) + (index - h.formsFrom) * 2, part, 2) != 2) return -1;
      const uint32_t to = h.formsFirst + get16(part);
      if (get16(part) != 0xFFFF && to < h.glyphs) found = static_cast<int32_t>(to);
      continue;
    }
    if (glyph == UINT32_MAX) {
      if (index_->readAt(h.entriesAt + (found >= 0 ? static_cast<uint32_t>(found) : index) * 4, part, 2) != 2) return found;
      glyph = get16(part);
    }
    if (index_->readAt(at + glyph / 64 * 10, part, 10) != 10) return found;
    if ((part[2 + glyph % 64 / 8] >> glyph % 8 & 1) == 0) continue;
    uint32_t k = get16(part);
    for (uint32_t c = 0; c < glyph % 64; ++c) k += part[2 + c / 8] >> c % 8 & 1;
    if (index_->readAt(at + kFormBlocks * 10 + k * 2, part, 2) != 2) return found;
    const uint32_t to = h.formsFirst + get16(part);
    if (get16(part) == 0xFFFF || to >= h.glyphs) continue;
    found = static_cast<int32_t>(to);
    if (vertical == 0 && upright) {  // the vertical form belongs to this glyph
      if (index_->readAt(h.entriesAt + to * 4, part, 2) != 2) return found;
      glyph = get16(part);
    }
  }
  return found;
}

bool TtfFamily::inMiddle(uint32_t style, uint32_t cp, uint32_t region) const {
  const StyleHead& h = head_.styles[style];
  return ((cp == 0xFF1A || cp == 0xFF1B ? h.colonInMiddle : h.stopInMiddle) >> region & 1) != 0;
}

// Where the ink of the full stop and of the colon is, in the form of each region.
void TtfFamily::measureStops(StyleHead* head) {
  head->stopInMiddle = head->colonInMiddle = 0;
  const auto file = storage_->openFont(sources_[head->file[0]].path);
  if (!file) return;
  TtfPages pages;
  if (!pages.open(file.get(), 16)) return;
  TtfLayoutTables tables(pages);
  uint16_t normal[2] = {};
  {
    TtfCharacters all(pages);
    uint32_t cp;
    uint16_t glyph;
    while (all.next(&cp, &glyph) && cp <= 0xFF1A) {
      if (cp == 0x3002) normal[0] = glyph;
      if (cp == 0xFF1A) normal[1] = glyph;
    }
  }
  if (normal[0] == 0 && normal[1] == 0) return;
  uint16_t glyphs[2][freeink::book::letterKinds::kRegions];
  for (uint32_t r = 0; r < freeink::book::letterKinds::kRegions; ++r) {
    TtfSwap locl;
    if (r > 0) locl = tables.swap("locl", kFontLanguages[r - 1], true);
    for (int k = 0; k < 2; ++k) {
      const uint16_t to = normal[k] != 0 ? locl.of(pages, normal[k]) : 0;
      glyphs[k][r] = to != 0 ? to : normal[k];
    }
  }
  std::unique_ptr<ttf::CardFace> face(new (std::nothrow) ttf::CardFace(sourceOf(file.get())));
  if (!face || ttf::parseFace(face->file.bytes, &face->face) != ttf::FaceStatus::Ok) return;
  ttf::Rasterizer engine;
  constexpr uint32_t kPpem = 64 * 32;
  const bool cff = face->face.outlines == ttf::Face::Outlines::Cff;
  if (!engine.allocate(ttf::planScratch(face->face, kPpem, cff ? ttf::kPoolBytesSd : ttf::kPoolBytesFlash, false, false, false))) return;
  for (int k = 0; k < 2; ++k) {
    for (uint32_t r = 0; r < freeink::book::letterKinds::kRegions; ++r) {
      EpdGlyph g{};
      if (glyphs[k][r] == 0 || engine.load(face->file.bytes, face->face, glyphs[k][r], kPpem, &g) != ttf::Status::Ok) continue;
      int32_t lo = INT32_MAX, hi = INT32_MIN, x, y;
      for (uint16_t i = 0; engine.outlinePoint(i, &x, &y); ++i) lo = std::min(lo, x), hi = std::max(hi, x);
      if (lo < hi && lo + hi > static_cast<int32_t>(kPpem) * 7 / 10) (k == 0 ? head->stopInMiddle : head->colonInMiddle) |= static_cast<uint8_t>(1u << r);
    }
  }
}

int32_t TtfFamily::indexOf(uint32_t style, uint32_t cp) {
  const StyleHead& h = head_.styles[style];
  for (uint32_t lo = 0, hi = h.ranges; lo < hi;) {
    const uint32_t mid = (lo + hi) / 2;
    uint8_t r[12];
    if (index_->readAt(h.rangesAt + mid * 12, r, 12) != 12) return -1;
    if (cp < get32(r)) hi = mid;
    else if (cp > get32(r + 4)) lo = mid + 1;
    else return static_cast<int32_t>(get32(r + 8) + cp - get32(r));
  }
  return -1;
}

int32_t TtfFamily::glyphAt(uint32_t style, uint32_t index) {
  uint8_t entry[2];
  return index_->readAt(head_.styles[style].entriesAt + index * 4, entry, 2) == 2 ? static_cast<int32_t>(get16(entry)) : -1;
}

TtfFamily::Run TtfFamily::runOf(uint32_t style, uint32_t index) const {
  if (head_.styles[style].formsAt != 0 && index >= head_.styles[style].formsFirst) return Run::of(index, 0);  // from the main file
  const std::vector<Run>& runs = runs_[style];
  const auto at = std::upper_bound(runs.begin(), runs.end(), index, [](uint32_t i, const Run& r) { return i < r.first; });
  return at == runs.begin() ? runs.front() : *(at - 1);
}

// In 1/16 px, rounded as FreeType's linearHoriAdvance.
uint32_t TtfFamily::advance(const StyleHead& s, const Run& run, uint32_t units, int pt) const {
  if (units == 0) return 0;
  const uint32_t size = ppem(s, pt, run.scaled), upem = head_.upem[s.file[run.source]];
  const uint64_t scale = ((static_cast<uint64_t>(size) << 16) + upem / 2) / upem;
  uint32_t a = static_cast<uint32_t>(((units * scale + 32) / 64 + (1 << 11)) >> 12);
  if ((s.made[run.source] & 1) != 0) a += static_cast<uint32_t>(ttf::emboldenStrength(size).x + 2) >> 2;
  return std::min<uint32_t>(a, 0x7FFF);
}

// --- Drawing -----------------------------------------------------------------

struct TtfFamily::Raster {
  ttf::Rasterizer engine;
  std::vector<std::unique_ptr<ttf::Face>> faces;  // of the sources; they stay
  // While letters are drawn:
  std::unique_ptr<TtfFile> file;
  std::unique_ptr<ttf::CardFile> card;
  int source = -1;
  TtfOutlineChanges changes;  // of the source, at `weight`
  int changesOf = -1;
  uint32_t weight = 0;
  struct Fit {
    int source = -1;
    bool bold = false;
    uint32_t weight = 0;
    uint32_t ppem = 0;
    Group group = Group::Other;
    bool scaled = false;
    ttf::StemFitReferences references;
  } fits[8];
  uint32_t nextFit = 0;
  // Two sectors of the image files.
  struct Sector {
    const void* owner = nullptr;
    uint32_t at = 0;
    uint8_t data[kSector];
  } sectors[2];
};

TtfFamily::~TtfFamily() = default;

bool TtfFamily::beginDraw() {
  if (!raster_) {
    raster_.reset(new (std::nothrow) Raster);
    if (!raster_) return false;
    raster_->faces.resize(sources_.size());
  }
  // The scratch block takes 11 to 23 KB, and the pages of the font 4 KB.
  return memory_.left == nullptr || memory_.left() > 34 * 1024;
}

void TtfFamily::endDraw() {
  if (!raster_) return;
  raster_->engine.release();
  raster_->card.reset();
  raster_->changes.close();
  raster_->changesOf = -1;
}

void TtfFamily::closeFont() {
  if (!raster_) return;
  endDraw();
  raster_->file.reset();
  raster_->source = -1;
}

// Draws a letter. The image stays valid until the next one.
TtfFamily::Group TtfFamily::groupOf(uint32_t style, uint32_t index) {
  const StyleHead& h = head_.styles[style];
  if (h.formsAt != 0 && index >= h.formsFirst) return Group::Other;
  if (groupStyle_ != style) {
    groupStyle_ = UINT32_MAX;
    // The first glyph of a character from `from` on: the glyphs are in the sequence of the characters.
    for (uint32_t k = 0; k < std::size(kGroups); ++k) {
      const uint32_t cp = kGroups[k].from;
      uint32_t glyph = h.glyphs;
      for (uint32_t lo = 0, hi = h.ranges; lo < hi;) {
        const uint32_t mid = (lo + hi) / 2;
        uint8_t r[12];
        if (index_->readAt(h.rangesAt + mid * 12, r, 12) != 12) return Group::Other;
        if (cp > get32(r + 4)) {
          lo = mid + 1;
        } else {
          glyph = get32(r + 8) + (cp > get32(r) ? cp - get32(r) : 0);
          hi = mid;
        }
      }
      groupStart_[k] = glyph;
    }
    groupStyle_ = style;
  }
  uint32_t k = std::size(kGroups);
  while (k > 1 && index < groupStart_[k - 1]) --k;
  return kGroups[k - 1].group;
}

uint16_t TtfFamily::ownGlyph(uint32_t style, uint32_t cp, uint8_t source) {
  const int32_t index = indexOf(style, cp);
  if (index < 0) return 0;
  const Run run = runOf(style, static_cast<uint32_t>(index));
  const int32_t glyph = run.source == source && !run.scaled ? glyphAt(style, static_cast<uint32_t>(index)) : 0;
  return glyph > 0 ? static_cast<uint16_t>(glyph) : 0;
}

bool TtfFamily::draw(uint32_t style, const Run& run, uint16_t glyph, int pt, Group group, uint8_t* record, const uint8_t** image) {
  const StyleHead& s = head_.styles[style];
  Raster& r = *raster_;
  const int source = s.file[run.source];
  if (r.source != source || !r.card) {
    if (r.source != source) {
      closeFont();
      r.file = storage_->openFont(sources_[static_cast<size_t>(source)].path);
      if (!r.file) return false;
    }
    r.source = -1;
    const size_t left = memory_.left != nullptr ? memory_.left() : SIZE_MAX;
    r.card.reset(new (std::nothrow) ttf::CardFile(sourceOf(r.file.get()), left > 90 * 1024 ? 40 : left > 52 * 1024 ? 24 : 8));
    if (!r.card) return false;
    auto& face = r.faces[static_cast<size_t>(source)];
    if (!face) {
      face.reset(new (std::nothrow) ttf::Face);
      if (!face || ttf::parseFace(r.card->bytes, face.get()) != ttf::FaceStatus::Ok) {
        face.reset();
        return false;
      }
    }
    r.source = source;
  }
  const ttf::Face& face = *r.faces[static_cast<size_t>(source)];
  FontBytes& bytes = r.card->bytes;
  const uint32_t size = ppem(s, pt, run.scaled);
  const bool bold = (s.made[run.source] & 1) != 0, slant = (s.made[run.source] & 2) != 0 && !run.upright;
  const bool fit = size <= ttf::kStemFitMaxPpem26_6;
  const bool cff = face.outlines == ttf::Face::Outlines::Cff;
  const ttf::ScratchPlan plan = ttf::planScratch(face, size, cff ? ttf::kPoolBytesSd : ttf::kPoolBytesFlash, bold, slant, fit);
  const ttf::ScratchPlan& now = r.engine.plan();
  if (!r.engine.allocated() || now.points < plan.points || now.contours < plan.contours || now.outputBytes < plan.outputBytes ||
      now.poolBytes < plan.poolBytes || now.maxPpem26_6 < size || now.decoderBytes < plan.decoderBytes) {
    r.engine.release();
    if (!r.engine.allocate(plan)) return false;
  }
  const uint32_t weight = s.weight[run.source];
  if (weight == 0) {
    r.engine.setChanges(nullptr);
  } else {
    if (r.changesOf != source || r.weight != weight) {
      r.changesOf = -1;
      // The places of the tables: the list at the start of the file.
      uint32_t fvar = 0, avar = 0, gvar = 0, length = 0;
      for (uint32_t k = 0, n = std::min<uint32_t>(bytes.u16(4), 64); k < n; ++k) {
        const uint32_t tag = bytes.u32(12 + 16 * k), at = bytes.u32(12 + 16 * k + 8);
        if (tag == 0x66766172) fvar = at;
        if (tag == 0x61766172) avar = at;
        if (tag == 0x67766172) gvar = at, length = bytes.u32(12 + 16 * k + 12);
      }
      if (!r.changes.open(ttfPlace(bytes, fvar, avar, weight), gvar, length, face.maxPoints) || bytes.ioError()) return false;
      r.changesOf = source;
      r.weight = weight;
    }
    r.engine.setChanges(&r.changes);
  }
  EpdGlyph g{};
  const auto load = [&]() -> ttf::Status {
    ttf::Status status = r.engine.load(bytes, face, glyph, size, &g);
    if (status == ttf::Status::Ok && bold) status = r.engine.embolden(ttf::emboldenStrength(size), &g);
    return status;
  };
  const ttf::StemFitReferences* references = nullptr;
  if (fit) {
    for (const Raster::Fit& f : r.fits) {
      if (f.source == source && f.ppem == size && f.bold == bold && f.weight == weight && f.group == group && f.scaled == run.scaled) references = &f.references;
    }
    if (references == nullptr) {
      Raster::Fit& f = r.fits[r.nextFit++ % (sizeof(r.fits) / sizeof(r.fits[0]))];
      f.source = -1;
      f.references = ttf::stemFitLines(face, size);
      const uint16_t o = ttf::glyphIndex(bytes, face, 'o');
      EpdGlyph m{};
      if (o != 0 && r.engine.load(bytes, face, o, size, &m) == ttf::Status::Ok) {
        if (bold) r.engine.embolden(ttf::emboldenStrength(size), &m);
        r.engine.measureStemFit(&f.references);
      }
      if (group != Group::Other) {
        // The heights of the letters themselves, as they are drawn.
        const auto measure = [&](uint16_t flat, uint16_t round, uint32_t at) {
          ttf::LetterHeight height;
          int32_t top = 0, bottom = 0;
          for (const uint16_t one : {flat, round}) {
            if (one == 0 || r.engine.load(bytes, face, one, at, &m) != ttf::Status::Ok) continue;
            if (bold) r.engine.embolden(ttf::emboldenStrength(at), &m);
            if (!r.engine.extent(&top, &bottom)) continue;
            (one == flat ? height.flat : height.round) = top;
            if (one == round) height.under = std::min<int32_t>(bottom, 0);
          }
          return height;
        };
        const auto of = [&](char16_t c) { return ttf::glyphIndex(bytes, face, c); };
        const uint32_t normal = ppem(s, pt, false);
        // The small capitals of the font, also for capitals that are made small beside them.
        const uint16_t smallH = group == Group::SmallCapitals ? ownGlyph(style, smallCapsBlock::glyphFor('h'), run.source) : 0;
        const uint16_t smallO = smallH != 0 ? ownGlyph(style, smallCapsBlock::glyphFor('o'), run.source) : 0;
        const ttf::LetterHeight small = smallH != 0 ? measure(smallH, smallO, normal) : ttf::LetterHeight{};
        if (group == Group::Figures) {
          ttf::setLetterLines(&f.references, measure(of('7'), of('0'), size), 0, {}, 0);
          f.references.hasCapHeight = false;
        } else if (group == Group::SmallCapitals && !run.scaled && small.flat > 0) {
          ttf::setLetterLines(&f.references, small, 0, {}, 0);
          f.references.hasCapHeight = false;
        } else {
          ttf::setLetterLines(&f.references, measure(of('x'), of('o'), size), 0, measure(of('H'), of('O'), size), run.scaled ? ttf::rowOf(small) : 0);
        }
      }
      if (bytes.ioError()) return false;
      f.source = source;
      f.ppem = size;
      f.bold = bold;
      f.weight = weight;
      f.group = group;
      f.scaled = run.scaled;
      references = &f.references;
    }
  }
  ttf::Status status = load();
  int32_t shift = 0, beside = 0;  // in px; in 1/16 px
  if (status == ttf::Status::Ok && references != nullptr && g.width > 0) {
    const bool across = !face.italic && !slant;
    const int32_t before = across ? r.engine.middleOfInk() : 0;
    status = r.engine.fit(*references, across, &g);
    // The stems moved to the pixels, but the width of the letter stays:
    // without this step, the spaces between the letters are uneven.
    if (status == ttf::Status::Ok && across) {
      const int32_t moved = r.engine.middleOfInk() - before;  // two times, in 1/64 px
      shift = (-moved + (moved <= 0 ? 64 : -64)) / 128;
      // The rest, less than half a pixel: the renderer counts it in (WordPlaces.h).
      beside = std::clamp<int32_t>((moved + shift * 128) / 8, -8, 8);
    }
    if (status != ttf::Status::Ok) status = load(), beside = 0;
  }
  if (status == ttf::Status::Ok && slant) status = r.engine.slant(&g);
  if (status == ttf::Status::Transient) return false;
  if (status == ttf::Status::Ok && g.width > 0) status = r.engine.rasterize(r.engine.output());
  if (status != ttf::Status::Ok) {  // a letter that cannot be drawn stays empty
    if (bytes.ioError()) return false;
    g = EpdGlyph{};
    ++stats_.failed;
  }
  ++stats_.drawn;
  record[0] = g.width;
  record[1] = g.height;
  put16(record + 2, g.width > 0 && g.height > 0 ? (static_cast<uint32_t>(g.width) * g.height + 3) / 4 : 0);
  put16(record + 4, static_cast<uint16_t>(g.left + shift));
  put16(record + 6, static_cast<uint16_t>(g.top + (g.top > -1024 && g.top < 1024 ? beside * 2048 : 0)));  // CpFont.h, topOf()
  *image = r.engine.output();
  return true;
}

// --- One size as a .cpfont file ----------------------------------------------

// The places are the ones of a .cpfont (CpFamily::Style), each style from its
// own 128 MB on. Behind the tables of each style comes the image file.
//
// The image file: a header sector; then for each style a list of its pages
// (u16 sector, 0: none), each with 32 records of 16 bytes: u8 width, u8 height,
// u16 bytes, i16 left, i16 top, u32 place, u16 width of the letter in font
// units, u16 check; and the images.
class TtfFamily::Size final : public FontFileSource {
 public:
  Size(std::shared_ptr<TtfFamily> family, int pt, bool reading, const char* prefix) : f_(std::move(family)), pt_(pt), reading_(reading), prefix_(prefix) {
    directoryEnd_ = kSector;
    for (uint32_t s = 0; s < kStyles; ++s) {
      directory_[s] = directoryEnd_;
      directoryEnd_ += (f_->head_.styles[s].glyphs + kRecords - 1) / kRecords * 2;
    }
    directoryEnd_ = (directoryEnd_ + kSector - 1) / kSector * kSector;
  }

  uint32_t size() const override { return f_->widths(); }  // another font: other page files
  uint32_t picturesPrint() const override { return f_->images(); }
  void release() override {
    std::vector<Recent>().swap(recent_);
    file_.reset();
    if (f_->memory_.left != nullptr && f_->memory_.left() < 56 * 1024) f_->knownForms_.reset();
    f_->raster_.reset();  // the next new letter makes it again
  }
  bool drawsImages() const override { return true; }
  const uint8_t* map(uint32_t offset, uint32_t len, uint32_t key) override {
    const uint32_t style = (offset >> kStyleShift) - 1;
    if (style >= kStyles) return nullptr;
    const StyleHead& h = f_->head_.styles[style];
    const uint32_t at = (offset & ((1u << kStyleShift) - 1)) - kShapingAt - kShapingHead;
    return at < h.shapingBytes && len <= h.shapingBytes - at ? f_->storage_->map(*f_->index_, h.shapingAt + at, len, key) : nullptr;
  }
  void unmap(const uint8_t* data) override { f_->storage_->unmap(data); }

  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    auto* out = static_cast<uint8_t*>(dst);
    if (offset < kHeadBytes) {
      if (len > kHeadBytes - offset) return -1;
      uint8_t head[kHeadBytes];
      makeHead(head);
      memcpy(out, head + offset, len);
      return static_cast<int32_t>(len);
    }
    const uint32_t style = (offset >> kStyleShift) - 1;
    if (style >= kStyles || f_->head_.styles[style].sources == 0) return -1;
    const uint32_t from = offset & ((1u << kStyleShift) - 1);
    const uint32_t images = placesOf(style).images;
    if (from >= kShapingAt) return shaping(style, from - kShapingAt, out, len);
    if (from >= images) return openImages() ? file_->readAt(from - images, out, len) : -1;
    for (uint32_t done = 0; done < len;) {
      const uint32_t n = part(style, from + done, out + done, len - done);
      if (n == 0) return -1;
      done += n;
    }
    return static_cast<int32_t>(len);
  }

  // The complete record of a glyph, as in a .cpfont. Draws it when it is new.
  bool image(uint8_t style, uint32_t index, uint8_t* record) override {
    uint8_t r[16];
    if (!recent(style, index, r) && !find(style, index, r)) {
      if (f_->stop_ && f_->stop_()) return false;
      prepare(style, &index, 1);
      if (!find(style, index, r)) return false;
    }
    memset(record, 0, 16);
    const auto advance = f_->advance(f_->head_.styles[style], f_->runOf(style, index), get16(r + 12), pt_);
    put16(record + 2, static_cast<uint16_t>(advance));
    record[0] = r[0];
    record[1] = r[1];
    memcpy(record + 4, r + 4, 4);
    memcpy(record + 8, r + 2, 2);
    memcpy(record + 12, r + 8, 4);
    return true;
  }

  bool inMiddle(uint8_t style, uint32_t cp, uint32_t region) override { return f_->inMiddle(style, cp, region); }
  int32_t form(uint8_t style, uint32_t index, uint32_t region, bool upright) override { return f_->form(style, index, region, upright); }

  // Draws the ones of these glyphs that are new.
  void prepare(uint8_t style, const uint32_t* index, uint32_t count) override {
    if (!openImages()) return;
    struct New {
      uint32_t index;
      uint16_t glyph, width;
      uint8_t record[16];
      bool ok;
    };
    std::vector<New> list;
    uint8_t r[16];
    recent_.clear();
    recent_.reserve(count > 1 ? count : 0);
    recentStyle_ = style;
    for (uint32_t k = 0; k < count; ++k) {
      if (find(style, index[k], r)) {
        if (count > 1) recent_.push_back({index[k], {}}), memcpy(recent_.back().record, r, 16);
        continue;
      }
      uint8_t entry[4];
      if (f_->index_->readAt(f_->head_.styles[style].entriesAt + index[k] * 4, entry, 4) != 4) return;
      if (list.empty()) list.reserve(count - k);
      list.push_back({index[k], static_cast<uint16_t>(get16(entry)), static_cast<uint16_t>(get16(entry + 2)), {}, false});
    }
    if (list.empty()) return;
    const uint32_t t0 = clock();
    if (!f_->beginDraw()) return;
    // In the order of the font file: the card reads forward.
    std::sort(list.begin(), list.end(), [&](const New& a, const New& b) {
      const uint8_t x = f_->runOf(style, a.index).source, y = f_->runOf(style, b.index).source;
      return x != y ? x < y : a.glyph < b.glyph;
    });
    uint32_t end = std::max(directoryEnd_, file_->size());
    uint32_t stored = 0;
    {
      Writer w(*file_, end);
      for (New& n : list) {
        if (f_->stop_ && f_->stop_()) break;
        const uint8_t* image = nullptr;
        n.ok = f_->draw(style, f_->runOf(style, n.index), n.glyph, pt_, f_->groupOf(style, n.index), n.record, &image);
        if (!n.ok) continue;
        put32(n.record + 8, w.at());
        const uint32_t t1 = clock();
        const uint32_t len = get16(n.record + 2);
        n.ok = len == 0 || w.put(image, len);
        stored += clock() - t1;
      }
      const uint32_t t1 = clock();
      const bool ok = w.flush();
      stored += clock() - t1;
      end = w.at();
      f_->endDraw();
      if (!ok) return;
    }
    const uint32_t t2 = clock();
    // Then the records, page after page: a record never names a missing image.
    std::sort(list.begin(), list.end(), [](const New& a, const New& b) { return a.index < b.index; });
    bool ok = true;
    struct Made {
      uint32_t page, sector;
    };
    std::vector<Made> made;
    made.reserve(list.size());
    // New pages lie one after the other, so several go to the card at once.
    constexpr uint32_t kPagesTogether = 8;
    std::unique_ptr<uint8_t[]> pages(new (std::nothrow) uint8_t[kPagesTogether * kSector]);
    uint32_t together = 0;
    const auto writePages = [&] {
      if (together > 0) ok = ok && file_->writeAt((end / kSector - together) * kSector, pages.get(), together * kSector);
      together = 0;
    };
    ok = pages != nullptr;
    end = (end + kSector - 1) / kSector * kSector;
    for (size_t k = 0; k < list.size() && ok;) {
      const uint32_t page = list[k].index / kRecords;
      uint32_t sector = 0;
      ok = pageOf(style, page, &sector);
      if (!ok) break;
      uint8_t* data = nullptr;
      if (sector == 0) {
        if (together == kPagesTogether) writePages();
        made.push_back({page, end / kSector});
        ok = ok && end / kSector < 0xFFFF;
        end += kSector;
        data = pages.get() + together++ * kSector;
        memset(data, 0, kSector);
      } else if (Raster::Sector* s = sectorAt(1, sector * kSector)) {
        data = s->data;
      } else {
        ok = false;
        break;
      }
      for (; k < list.size() && list[k].index / kRecords == page; ++k) {
        if (!list[k].ok) continue;
        put16(list[k].record + 12, list[k].width);
        put16(list[k].record + 14, check(style, list[k].index, list[k].record));
        memcpy(data + list[k].index % kRecords * 16, list[k].record, 16);
      }
      if (sector != 0) ok = ok && file_->writeAt(sector * kSector, data, kSector);
    }
    writePages();
    // At last the lists of the pages.
    for (size_t k = 0; k < made.size() && ok;) {
      const uint32_t at = (directory_[style] + made[k].page * 2) / kSector * kSector;
      Raster::Sector* d = sectorAt(0, at);
      ok = d != nullptr;
      for (; ok && k < made.size() && (directory_[style] + made[k].page * 2) / kSector * kSector == at; ++k) {
        put16(d->data + (directory_[style] + made[k].page * 2) % kSector, made[k].sector);
      }
      ok = ok && file_->writeAt(at, d->data, kSector);
    }
    if (!ok) forget();
    file_->sync();
    f_->stats_.storeUs += clock() - t2 + stored;
    f_->stats_.drawUs += t2 - t0 - stored;
  }

 private:
  static constexpr uint32_t kStyleShift = 27;
  // The records that prepare() found, for the image() of each: a Chinese page
  // has up to 240 letters, and each lookup is a read of the card.
  struct Recent {
    uint32_t index;
    uint8_t record[16];
  };
  std::vector<Recent> recent_;
  uint32_t recentStyle_ = 0;
  bool recent(uint32_t style, uint32_t index, uint8_t* record) const {
    if (style != recentStyle_) return false;
    for (const Recent& r : recent_) {
      if (r.index != index) continue;
      memcpy(record, r.record, 16);
      return true;
    }
    return false;
  }
  static constexpr uint32_t kHeadBytes = 32 + kStyles * 32;
  static constexpr uint32_t kShapingHead = 20;
  static constexpr uint32_t kShapingAt = 1u << 26;  // of a style: behind each image file, which has at most 32 MB

  // Where the parts of a style are, from its start. The ranges are at 0.
  struct Places {
    uint32_t records, left, right, matrix, ligatures, images;
  };
  Places placesOf(uint32_t style) const {
    const StyleHead& h = f_->head_.styles[style];
    Places p;
    p.records = h.ranges * 12u;
    p.left = p.records + h.glyphs * 16;
    p.right = p.left + h.left * 3u;
    p.matrix = p.right + h.right * 3u;
    p.ligatures = p.matrix + static_cast<uint32_t>(h.leftClasses) * h.rightClasses;
    p.images = p.ligatures + h.ligatures * 8u;  // directly behind them: CpFamily expects it
    return p;
  }

  void makeHead(uint8_t* head) const {
    memset(head, 0, kHeadBytes);
    memcpy(head, "CPFONT\0\0", 8);
    head[8] = 4;
    put16(head + 10, 1u | f_->head_.styles[0].flags | (f_->head_.styles[0].formsAt != 0 ? static_cast<uint32_t>(CpFamily::kHasForms) : 0u) | (reading_ ? 0u : static_cast<uint32_t>(CpFamily::kSupportSize)));
    for (uint32_t s = 0; s < kStyles; ++s) {
      const StyleHead& h = f_->head_.styles[s];
      if (h.sources == 0) continue;
      uint8_t* t = head + 32 + head[12]++ * 32;
      const uint32_t upem = f_->head_.upem[h.file[0]], size = ppemOf(pt_);
      const int64_t scale = ((static_cast<int64_t>(size) << 16) + upem / 2) / upem;
      const auto fix = [&](int32_t v) { return static_cast<int32_t>(v >= 0 ? (v * scale + 0x8000) >> 16 : -((-v * scale + 0x8000) >> 16)); };
      t[0] = static_cast<uint8_t>(s);
      put32(t + 4, h.ranges);
      put32(t + 8, h.glyphs);
      t[12] = static_cast<uint8_t>(std::min<int32_t>(255, (fix(h.height) + 32) >> 6));
      put16(t + 13, static_cast<uint16_t>((fix(h.ascender) + 63) >> 6));
      put16(t + 15, static_cast<uint16_t>(fix(h.descender) >> 6));
      put16(t + 17, h.left);
      put16(t + 19, h.right);
      t[21] = h.leftClasses;
      t[22] = h.rightClasses;
      t[23] = h.ligatures;
      put32(t + 24, (s + 1) << kStyleShift);
      if (h.shapingBytes > 0) put32(t + 28, ((s + 1) << kStyleShift) + kShapingAt);
    }
  }

  uint32_t clock() const { return f_->memory_.clockUs != nullptr ? f_->memory_.clockUs() : 0; }

  static uint16_t check(uint32_t style, uint32_t index, const uint8_t* record) {
    const uint32_t key[2] = {style, index};
    const uint32_t h = fnv(fnv(kFnv, key, sizeof(key)), record, 14);
    return static_cast<uint16_t>((h ^ h >> 16) | 1u);
  }

  bool openImages() {
    if (failed_) return false;
    if (!file_ && f_->memory_.left != nullptr && f_->memory_.left() < 8 * 1024) return false;  // the file, and the tools
    // The sectors are there, also when another size gave them up (release).
    if (!f_->raster_ && !(f_->beginDraw(), f_->raster_)) return false;
    if (file_) return true;
    char name[24];
    snprintf(name, sizeof(name), "%s%d.bin", prefix_, pt_);
    const std::string path = f_->fileName(name);
    uint32_t want[4] = {0x49544F58, kImagesVersion, f_->images(), directoryEnd_}, have[4] = {};
    file_ = f_->storage_->open(path, false);
    if (file_ && file_->size() >= directoryEnd_ && file_->readAt(0, have, sizeof(have)) == static_cast<int32_t>(sizeof(have)) &&
        memcmp(want, have, sizeof(want)) == 0) {
      return true;
    }
    // A new file: empty lists.
    forget();
    file_.reset();
    file_ = f_->storage_->open(path, true);
    bool ok = file_ != nullptr;
    uint8_t zero[kSector] = {};
    for (uint32_t at = 0; at < directoryEnd_ && ok; at += kSector) ok = file_->writeAt(at, zero, kSector);
    memcpy(zero, want, sizeof(want));
    ok = ok && file_->sync() && file_->writeAt(0, zero, kSector) && file_->sync();
    if (!ok) file_.reset();
    failed_ = !ok;
    return ok;
  }

  Raster::Sector* take(uint32_t which) { return &f_->raster_->sectors[which]; }
  Raster::Sector* sectorAt(uint32_t which, uint32_t at) {
    Raster::Sector* s = take(which);
    if (s->owner == this && s->at == at) return s;
    s->owner = nullptr;
    if (file_->readAt(at, s->data, kSector) != static_cast<int32_t>(kSector)) return nullptr;
    s->owner = this;
    s->at = at;
    return s;
  }
  void forget() {
    if (!f_->raster_) return;
    for (auto& s : f_->raster_->sectors) s.owner = nullptr;
  }
  bool pageOf(uint32_t style, uint32_t page, uint32_t* sector) {
    const uint32_t at = directory_[style] + page * 2;
    const Raster::Sector* d = sectorAt(0, at / kSector * kSector);
    if (d == nullptr) return false;
    *sector = get16(d->data + at % kSector);
    return true;
  }
  bool find(uint32_t style, uint32_t index, uint8_t* record) {
    if (index >= f_->head_.styles[style].glyphs || !openImages()) return false;
    uint32_t sector = 0;
    if (!pageOf(style, index / kRecords, &sector) || sector == 0) return false;
    const Raster::Sector* s = sectorAt(1, sector * kSector);
    if (s == nullptr) return false;
    memcpy(record, s->data + index % kRecords * 16, 16);
    return get16(record + 14) == check(style, index, record) && get32(record + 8) + get16(record + 2) <= std::max(file_->size(), directoryEnd_);
  }

  // The layout tables for the shaper, with their header.
  int32_t shaping(uint32_t style, uint32_t at, uint8_t* out, uint32_t len) {
    const StyleHead& h = f_->head_.styles[style];
    if (h.shapingBytes == 0 || at > kShapingHead + h.shapingBytes || len > kShapingHead + h.shapingBytes - at) return -1;
    uint8_t head[kShapingHead] = {'C', 'P', 'S', 'H', 2};
    put32(head + 8, ppemOf(pt_));
    put32(head + 12, h.shapingBytes);
    put32(head + 16, h.shapingKey);
    const uint32_t first = at < kShapingHead ? std::min(len, kShapingHead - at) : 0;
    memcpy(out, head + std::min(at, kShapingHead), first);
    if (first == len) return static_cast<int32_t>(len);
    const auto rest = static_cast<int32_t>(len - first);
    return f_->index_->readAt(h.shapingAt + at + first - kShapingHead, out + first, len - first) == rest ? static_cast<int32_t>(len) : -1;
  }

  // The next bytes of the tables, at most to the end of an item. 0: no such place.
  uint32_t part(uint32_t style, uint32_t at, uint8_t* out, uint32_t len) {
    const StyleHead& h = f_->head_.styles[style];
    const Places p = placesOf(style);
    const auto copy = [&](uint32_t from, uint32_t end) -> uint32_t {
      const uint32_t n = std::min(len, end - at);
      return f_->index_->readAt(from, out, n) == static_cast<int32_t>(n) ? n : 0;
    };
    if (at < p.records) return copy(h.rangesAt + at, p.records);
    if (at < p.left) {  // records: only the widths; image() has the rest
      const uint32_t first = (at - p.records) / 16, skip = (at - p.records) % 16;
      uint8_t entries[16 * 4];
      const uint32_t n = std::min<uint32_t>({16, h.glyphs - first, (len + skip + 15) / 16});
      if (f_->allSame(style, first, n)) {
        for (uint32_t k = 0; k < n; ++k) put16(entries + k * 4 + 2, f_->head_.upem[h.file[0]]);
      } else if (f_->index_->readAt(h.entriesAt + first * 4, entries, n * 4) != static_cast<int32_t>(n * 4)) {
        return 0;
      }
      const std::vector<Run>& runs = f_->runs_[style];
      const Run* run = &*(std::upper_bound(runs.begin() + 1, runs.end(), first, [](uint32_t i, const Run& r) { return i < r.first; }) - 1);
      const Run* const end = f_->runs_[style].data() + f_->runs_[style].size();
      uint32_t done = 0;
      for (uint32_t k = 0; k < n; ++k) {
        while (run + 1 < end && run[1].first <= first + k) ++run;
        uint8_t record[16] = {};
        put16(record + 2, f_->advance(h, *run, get16(entries + k * 4 + 2), pt_));
        const uint32_t from = k == 0 ? skip : 0, m = std::min(16 - from, len - done);
        memcpy(out + done, record + from, m);
        done += m;
      }
      return done;
    }
    if (at < p.right) return copy(h.leftAt + at - p.left, p.right);
    if (at < p.matrix) return copy(h.rightAt + at - p.right, p.matrix);
    if (at < p.ligatures) {  // a part of a row of kerning values
      const uint32_t row = (at - p.matrix) / h.rightClasses, column = (at - p.matrix) % h.rightClasses;
      const uint32_t n = std::min<uint32_t>(h.rightClasses - column, len);
      int16_t values[255];
      if (f_->index_->readAt(h.matrixAt + (row * h.rightClasses + column) * 2, values, n * 2) != static_cast<int32_t>(n * 2)) return 0;
      const int32_t upem = f_->head_.upem[h.file[0]];
      for (uint32_t k = 0; k < n; ++k) {
        // units * pt * 150 / 72 / upem in 1/16 px, half to even
        const int64_t over = static_cast<int64_t>(values[k]) * pt_ * 150 * 16;
        const int64_t under = 72LL * upem, a = over < 0 ? -over : over;
        int64_t v = a / under;
        const int64_t twice = 2 * (a - v * under);
        if (twice > under || (twice == under && (v & 1) != 0)) ++v;
        v = over < 0 ? -v : v;
        out[k] = static_cast<uint8_t>(static_cast<int8_t>(v < -128 ? -128 : v > 127 ? 127 : v));
      }
      return n;
    }
    return copy(h.ligaturesAt + at - p.ligatures, p.images);
  }

  std::shared_ptr<TtfFamily> f_;
  int pt_;
  bool reading_;
  const char* prefix_;
  std::unique_ptr<TtfFile> file_;
  bool failed_ = false;
  uint32_t directory_[kStyles] = {};
  uint32_t directoryEnd_ = 0;
};

int TtfFamily::addTo(CpFamily& family, int readingPt, Reopen reopen) {
  // The same sizes as the font builder makes (fonts/src/core/sizes.ts).
  const StyleHead& h = head_.styles[0];
  const uint32_t upem = head_.upem[h.file[0]];
  const uint32_t line = h.height > 0 ? static_cast<uint32_t>(h.height) : upem * 12 / 10;
  const uint32_t capital = h.capHeight > 0 ? h.capHeight : upem * 7 / 10;
  const int dropCap = static_cast<int>((static_cast<uint32_t>(readingPt) * (capital + line) * 2 + capital) / (capital * 2));
  std::vector<int> sizes = {readingPt - 4, readingPt - 2, readingPt, readingPt + 2, readingPt + 6, dropCap};
  std::sort(sizes.begin(), sizes.end());
  sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
  return addSizes(family, sizes.data(), sizes.size(), readingPt, "", std::move(reopen));
}

int TtfFamily::addSizes(CpFamily& family, const int* sizes, size_t many, int readingPt, const char* prefix, Reopen reopen) {
  int count = 0;
  struct Open {
    std::shared_ptr<TtfFamily> always;  // without reopen
    std::weak_ptr<TtfFamily> now;       // its sizes keep it
    Reopen again;
  };
  auto open = std::make_shared<Open>();
  if (reopen) open->now = shared_from_this();
  else open->always = shared_from_this();
  open->again = std::move(reopen);
  family.setMaker([open, readingPt, prefix](int pt) -> std::unique_ptr<FontFileSource> {
    std::shared_ptr<TtfFamily> f = open->always ? open->always : open->now.lock();
    if (!f) open->now = f = open->again();
    return f ? std::unique_ptr<FontFileSource>(new (std::nothrow) Size(f, pt, pt == readingPt, prefix)) : nullptr;
  });
  for (size_t k = 0; k < many; ++k) {
    const int pt = sizes[k];
    if (pt < 6 || pt > 60) continue;
    char name[24];
    snprintf(name, sizeof(name), "ttf_%d", pt);
    std::unique_ptr<Size> size(new (std::nothrow) Size(shared_from_this(), pt, pt == readingPt, prefix));
    if (size && family.addFile(name, std::move(size))) ++count;
  }
  return count;
}

}  // namespace xo
