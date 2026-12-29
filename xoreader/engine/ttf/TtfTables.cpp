#include "TtfTables.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace xo {

bool TtfPages::open(TtfFile* file, uint32_t pages, uint8_t* block) {
  file_ = file;
  size_ = file != nullptr ? file->size() : 0;
  failed_ = false;
  lastTag_ = UINT32_MAX;
  if (size_ < 12 || size_ > 0xFFFE * kPage) return false;
  count_ = std::max<uint32_t>(4, std::min(pages, size_ / kPage + 1));
  own_.reset(block == nullptr ? new (std::nothrow) uint8_t[count_ * kPage] : nullptr);
  data_ = block != nullptr ? block : own_.get();
  tags_.reset(new (std::nothrow) uint16_t[count_]());
  if (data_ == nullptr || !tags_) return false;
  const uint32_t magic = u32(0);
  return !failed_ && (magic == 0x00010000 || magic == 0x4F54544F || magic == 0x74727565);
}

const uint8_t* TtfPages::page(uint32_t at) {
  const uint32_t no = at / kPage;
  if (no == lastTag_) return last_;
  if (at >= size_) {
    failed_ = true;
    return nullptr;
  }
  const uint32_t slot = no % count_;
  uint8_t* p = data_ + slot * kPage;
  if (tags_[slot] != no + 1) {
    const uint32_t len = std::min(kPage, size_ - no * kPage);
    tags_[slot] = 0;
    if (lastTag_ != UINT32_MAX && lastTag_ % count_ == slot) lastTag_ = UINT32_MAX;
    if (file_->readAt(no * kPage, p, len) != static_cast<int32_t>(len)) {
      failed_ = true;
      return nullptr;
    }
    if (len < kPage) memset(p + len, 0, kPage - len);
    tags_[slot] = static_cast<uint16_t>(no + 1);
  }
  lastTag_ = no;
  last_ = p;
  return p;
}

uint32_t TtfPages::table(const char* tag, uint32_t* length) {
  const uint32_t want = static_cast<uint32_t>(static_cast<uint8_t>(tag[0])) << 24 | static_cast<uint32_t>(static_cast<uint8_t>(tag[1])) << 16 |
                        static_cast<uint32_t>(static_cast<uint8_t>(tag[2])) << 8 | static_cast<uint8_t>(tag[3]);
  const uint32_t n = std::min<uint32_t>(u16(4), 64);
  for (uint32_t k = 0; k < n; ++k) {
    if (u32(12 + 16 * k) != want) continue;
    const uint32_t at = u32(12 + 16 * k + 8), len = u32(12 + 16 * k + 12);
    if (at >= size_ || len > size_ - at) return 0;
    if (length != nullptr) *length = len;
    return at;
  }
  return 0;
}

// --- cmap --------------------------------------------------------------------

TtfCharacters::TtfCharacters(TtfPages& t) : t_(t) {
  static constexpr uint16_t kOrder[][2] = {{3, 10}, {0, 6}, {0, 4}, {3, 1}, {0, 3}, {0, 2}, {0, 1}, {0, 0}, {3, 0}};
  uint32_t length = 0;
  const uint32_t cmap = t.table("cmap", &length);
  if (cmap == 0) return;
  uint32_t best = sizeof(kOrder) / sizeof(kOrder[0]);
  for (uint32_t k = 0, n = std::min<uint32_t>(t.u16(cmap + 2), 64); k < n; ++k) {
    const uint32_t r = cmap + 4 + 8 * k, sub = t.u32(r + 4);
    if (sub >= length) continue;
    const uint16_t format = t.u16(cmap + sub);
    for (uint32_t o = 0; o < best; ++o) {
      if (kOrder[o][0] == t.u16(r) && kOrder[o][1] == t.u16(r + 2) && (format == 4 || format == 12)) {
        best = o;
        at_ = cmap + sub;
        format_ = format;
        shift_ = o == 8 ? 0xF000 : 0;  // a symbol font: also its plain numbers
        break;
      }
    }
  }
  if (format_ == 12) count_ = std::min<uint32_t>(t.u32(at_ + 12), 0x20000);
  if (format_ == 4) count_ = t.u16(at_ + 6) / 2;
}

bool TtfCharacters::next(uint32_t* cp, uint16_t* glyph) {
  for (;;) {
    if (t_.failed()) return false;
    if (!in_) {
      if (k_ >= count_) return false;
      if (format_ == 12) {
        const uint32_t g = at_ + 16 + 12 * k_;
        cp_ = start_ = t_.u32(g);
        end_ = std::min<uint32_t>(t_.u32(g + 4), 0x10FFFF);
        glyph_ = t_.u32(g + 8);
      } else {
        end_ = std::min<uint32_t>(t_.u16(at_ + 14 + 2 * k_), 0xFFFE);
        cp_ = start_ = t_.u16(at_ + 16 + 2 * count_ + 2 * k_);
        delta_ = t_.u16(at_ + 16 + 4 * count_ + 2 * k_);
        rangeAt_ = at_ + 16 + 6 * count_ + 2 * k_;
        range_ = t_.u16(rangeAt_);
      }
      ++k_;
      in_ = true;
    }
    if (cp_ > end_ || cp_ < start_) {
      in_ = false;
      continue;
    }
    const uint32_t c = cp_++;
    uint32_t g;
    if (format_ == 12) {
      g = glyph_ + (c - start_);
      if (g > 0xFFFF) g = 0;
    } else {
      g = c;
      if (range_ != 0) {
        const uint32_t where = rangeAt_ + range_ + 2 * (c - start_);
        g = where + 1 < t_.size() ? t_.u16(where) : 0;
        if (g == 0) continue;
      }
      g = (g + delta_) & 0xFFFF;
    }
    if (g == 0) continue;
    *cp = shift_ != 0 && c >= shift_ ? c - shift_ : c;
    *glyph = static_cast<uint16_t>(g);
    return true;
  }
}

// --- GSUB, GPOS, kern --------------------------------------------------------

TtfLayoutTables::TtfLayoutTables(TtfPages& t) : t_(t), gsub_(t.table("GSUB")), gpos_(t.table("GPOS")), kern_(t.table("kern")) {}

void TtfLayoutTables::setPlace(const TtfPlace& place) {
  const uint32_t gdef = t_.table("GDEF");
  if (gdef == 0 || t_.u32(gdef) < 0x00010003) return;
  const uint32_t store = t_.u32(gdef + 14);
  if (store != 0) changes_.open(t_, gdef + store, place);
}

std::vector<uint16_t> TtfLayoutTables::lookups(bool gpos, std::initializer_list<const char*> features) {
  std::vector<uint16_t> out;
  const uint32_t table = gpos ? gpos_ : gsub_;
  if (table == 0) return out;
  const uint32_t list = table + t_.u16(table + 6);
  for (uint32_t k = 0, n = t_.u16(list); k < n && !t_.failed(); ++k) {
    const uint32_t tag = t_.u32(list + 2 + 6 * k);
    bool wanted = false;
    for (const char* f : features) {
      wanted = wanted || tag == (static_cast<uint32_t>(f[0]) << 24 | static_cast<uint32_t>(f[1]) << 16 | static_cast<uint32_t>(f[2]) << 8 |
                                 static_cast<uint32_t>(f[3]));
    }
    if (!wanted) continue;
    const uint32_t f = list + t_.u16(list + 6 + 6 * k);
    for (uint32_t i = 0, m = t_.u16(f + 2); i < m && out.size() < 64; ++i) {
      const uint16_t lookup = t_.u16(f + 4 + 2 * i);
      if (std::find(out.begin(), out.end(), lookup) == out.end()) out.push_back(lookup);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

uint32_t TtfLayoutTables::subtableCount(uint32_t table, uint16_t lookup, uint32_t* lookupAt) {
  const uint32_t list = table + t_.u16(table + 8);
  if (lookup >= t_.u16(list)) return 0;
  *lookupAt = list + t_.u16(list + 2 + 2 * lookup);
  return t_.u16(*lookupAt + 4);
}

TtfLayoutTables::Subtable TtfLayoutTables::subtable(bool gpos, uint32_t lookupAt, uint32_t index) {
  const uint16_t type = t_.u16(lookupAt);
  const uint32_t at = lookupAt + t_.u16(lookupAt + 6 + 2 * index);
  if (type == (gpos ? 9 : 7)) return {at + t_.u32(at + 4), t_.u16(at + 2)};
  return {at, type};
}

int32_t TtfLayoutTables::coverage(uint32_t at, uint16_t glyph) {
  const uint16_t format = t_.u16(at);
  uint32_t lo = 0, hi = t_.u16(at + 2);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (format == 1) {
      const uint16_t g = t_.u16(at + 4 + 2 * mid);
      if (g == glyph) return static_cast<int32_t>(mid);
      if (g < glyph) lo = mid + 1;
      else hi = mid;
    } else {
      const uint32_t r = at + 4 + 6 * mid;
      const uint16_t first = t_.u16(r);
      if (glyph < first) hi = mid;
      else if (glyph > t_.u16(r + 2)) lo = mid + 1;
      else return t_.u16(r + 4) + glyph - first;
    }
  }
  return -1;
}

uint16_t TtfLayoutTables::classOf(uint32_t at, uint16_t glyph) {
  if (t_.u16(at) == 1) {
    const uint32_t k = static_cast<uint32_t>(glyph) - t_.u16(at + 2);
    return k < t_.u16(at + 4) ? t_.u16(at + 6 + 2 * k) : 0;
  }
  uint32_t lo = 0, hi = t_.u16(at + 2);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2, r = at + 4 + 6 * mid;
    if (glyph < t_.u16(r)) hi = mid;
    else if (glyph > t_.u16(r + 2)) lo = mid + 1;
    else return t_.u16(r + 4);
  }
  return 0;
}

uint16_t TtfLayoutTables::single(const std::vector<uint16_t>& lookups, uint16_t glyph) {
  for (const uint16_t lookup : lookups) {
    uint32_t l = 0;
    for (uint32_t k = 0, n = subtableCount(gsub_, lookup, &l); k < n; ++k) {
      const Subtable s = subtable(false, l, k);
      if (s.type != 1) continue;
      const int32_t i = coverage(s.at + t_.u16(s.at + 2), glyph);
      if (i < 0) continue;
      return t_.u16(s.at) == 1 ? static_cast<uint16_t>(glyph + t_.u16(s.at + 4)) : t_.u16(s.at + 6 + 2 * static_cast<uint32_t>(i));
    }
  }
  return 0;
}

std::vector<TtfLayoutTables::Ligature> TtfLayoutTables::ligatures(const std::vector<uint16_t>& lookups) {
  std::vector<Ligature> out;
  for (const uint16_t lookup : lookups) {
    uint32_t l = 0;
    for (uint32_t k = 0, n = subtableCount(gsub_, lookup, &l); k < n; ++k) {
      const Subtable s = subtable(false, l, k);
      if (s.type != 4) continue;
      const uint32_t cover = s.at + t_.u16(s.at + 2);
      const uint16_t format = t_.u16(cover), entries = t_.u16(cover + 2);
      uint32_t index = 0;
      for (uint32_t e = 0; e < entries && !t_.failed(); ++e) {
        const uint32_t r = cover + 4 + (format == 1 ? 2 : 6) * e;
        const uint32_t first = t_.u16(r), last = format == 1 ? first : t_.u16(r + 2);
        for (uint32_t g = first; g <= last; ++g, ++index) {
          const uint32_t set = s.at + t_.u16(s.at + 6 + 2 * index);
          for (uint32_t i = 0, m = t_.u16(set); i < m && out.size() < 256 && !t_.failed(); ++i) {
            const uint32_t lig = set + t_.u16(set + 2 + 2 * i);
            const uint16_t count = t_.u16(lig + 2);
            if (count < 2 || count > 4) continue;
            Ligature made{{static_cast<uint16_t>(g), 0, 0, 0}, static_cast<uint8_t>(count), t_.u16(lig)};
            for (uint32_t c = 1; c < count; ++c) made.parts[c] = t_.u16(lig + 2 + 2 * c);
            out.push_back(made);
          }
        }
      }
    }
  }
  return out;
}

}  // namespace xo
