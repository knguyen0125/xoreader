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
  if (size_ < 12 || size_ > 256u * 1024 * 1024) return false;
  count_ = std::max<uint32_t>(4, std::min(pages, size_ / kPage + 1)) & ~1u;
  own_.reset(block == nullptr ? new (std::nothrow) uint8_t[count_ * kPage] : nullptr);
  data_ = block != nullptr ? block : own_.get();
  tags_.reset(new (std::nothrow) uint32_t[count_]());
  older_.reset(new (std::nothrow) uint8_t[count_ / 2]());
  if (data_ == nullptr || !tags_ || !older_) return false;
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
  const uint32_t pair = no % (count_ / 2);
  const uint32_t slot = pair * 2 + (tags_[pair * 2] == no + 1 ? 0u : tags_[pair * 2 + 1] == no + 1 ? 1u : older_[pair]);
  older_[pair] = slot % 2 == 0 ? 1 : 0;
  uint8_t* p = data_ + slot * kPage;
  if (tags_[slot] != no + 1) {
    const uint32_t len = std::min(kPage, size_ - no * kPage);
    tags_[slot] = 0;
    ++reads_;
    if (last_ == p) lastTag_ = UINT32_MAX;
    if (file_->readAt(no * kPage, p, len) != static_cast<int32_t>(len)) {
      failed_ = true;
      return nullptr;
    }
    if (len < kPage) memset(p + len, 0, kPage - len);
    tags_[slot] = no + 1;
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

TtfSwap TtfLayoutTables::swap(const char* feature, const char* language, bool must) {
  TtfSwap out;
  if (gsub_ == 0) return out;
  const auto tagOf = [](const char* t) {
    return static_cast<uint32_t>(static_cast<uint8_t>(t[0])) << 24 | static_cast<uint32_t>(static_cast<uint8_t>(t[1])) << 16 |
           static_cast<uint32_t>(static_cast<uint8_t>(t[2])) << 8 | static_cast<uint8_t>(t[3]);
  };
  const uint32_t scripts = gsub_ + t_.u16(gsub_ + 4), features = gsub_ + t_.u16(gsub_ + 6);
  uint32_t script = 0;
  for (const char* want : {"hani", "kana", "DFLT"}) {
    for (uint32_t k = 0, n = std::min<uint32_t>(t_.u16(scripts), 256); k < n && script == 0; ++k) {
      if (t_.u32(scripts + 2 + 6 * k) == tagOf(want)) script = scripts + t_.u16(scripts + 6 + 6 * k);
    }
    if (script != 0) break;
  }
  if (script == 0) return out;
  uint32_t system = 0;
  for (uint32_t k = 0, n = std::min<uint32_t>(t_.u16(script + 2), 256); k < n && system == 0; ++k) {
    if (t_.u32(script + 4 + 6 * k) == tagOf(language)) system = script + t_.u16(script + 8 + 6 * k);
  }
  if (system == 0 && !must && t_.u16(script) != 0) system = script + t_.u16(script);
  if (system == 0) return out;
  std::vector<uint16_t> lookups;
  const uint32_t all = t_.u16(features);
  for (uint32_t k = 0, n = std::min<uint32_t>(t_.u16(system + 4), 512); k < n && !t_.failed(); ++k) {
    const uint32_t f = t_.u16(system + 6 + 2 * k);
    if (f >= all || t_.u32(features + 2 + 6 * f) != tagOf(feature)) continue;
    const uint32_t at = features + t_.u16(features + 6 + 6 * f);
    for (uint32_t i = 0, m = t_.u16(at + 2); i < m && lookups.size() < 16; ++i) lookups.push_back(t_.u16(at + 4 + 2 * i));
  }
  std::sort(lookups.begin(), lookups.end());
  lookups.erase(std::unique(lookups.begin(), lookups.end()), lookups.end());
  return swapOf(lookups);
}

TtfSwap TtfLayoutTables::exchanged(const TtfPlace& place) {
  if (gsub_ == 0) return {};
  // A file with a fixed weight has these letters as a normal rule.
  std::vector<uint16_t> lookups = this->lookups(false, {"rvrn", "rclt"});
  const uint32_t offset = t_.u32(gsub_) >= 0x00010001 ? t_.u32(gsub_ + 10) : 0;
  if (offset == 0) return swapOf(lookups);
  const uint32_t variations = gsub_ + offset, features = gsub_ + t_.u16(gsub_ + 6);
  // An axis that has no value here is at its default: 0.
  const auto holds = [&](uint32_t set) {
    for (uint32_t k = 0, n = t_.u16(set); k < n; ++k) {
      const uint32_t c = set + t_.u32(set + 2 + 4 * k);
      if (t_.failed() || t_.u16(c) != 1) return false;  // a condition of a later version: not known
      const int32_t at = place.at(t_.u16(c + 2));
      if (at < t_.i16(c + 4) || at > t_.i16(c + 6)) return false;
    }
    return !t_.failed();
  };
  for (uint32_t k = 0, n = std::min<uint32_t>(t_.u32(variations + 4), 1024); k < n && !t_.failed(); ++k) {
    const uint32_t conditions = t_.u32(variations + 8 + 8 * k), exchange = t_.u32(variations + 12 + 8 * k);
    if (conditions != 0 && !holds(variations + conditions)) continue;
    if (exchange == 0) break;
    const uint32_t table = variations + exchange;
    lookups.clear();  // these rules take the place of the normal ones
    for (uint32_t i = 0, m = t_.u16(table + 4); i < m && !t_.failed(); ++i) {
      const uint32_t feature = t_.u16(table + 6 + 6 * i), at = table + t_.u32(table + 8 + 6 * i);
      if (feature >= t_.u16(features)) continue;
      const uint32_t tag = t_.u32(features + 2 + 6 * feature);
      bool on = false;  // the features that are on without a wish of the reader
      for (const uint32_t t : {0x7276726Eu /* rvrn */, 0x72636C74u /* rclt */, 0x726C6967u /* rlig */, 0x63636D70u /* ccmp */, 0x63616C74u /* calt */}) on = on || tag == t;
      for (uint32_t j = 0, l = on ? t_.u16(at + 2) : 0; j < l && lookups.size() < 256; ++j) lookups.push_back(t_.u16(at + 4 + 2 * j));
    }
    break;  // only the first one that is true
  }
  std::sort(lookups.begin(), lookups.end());
  lookups.erase(std::unique(lookups.begin(), lookups.end()), lookups.end());
  return swapOf(lookups);
}

TtfSwap TtfLayoutTables::swapOf(const std::vector<uint16_t>& lookups) {
  TtfSwap out;
  for (const uint16_t lookup : lookups) {
    uint32_t l = 0;
    for (uint32_t k = 0, n = subtableCount(gsub_, lookup, &l); k < n && out.parts_.size() < 32 && !t_.failed(); ++k) {
      const Subtable s = subtable(false, l, k);
      if (s.type != 1) continue;
      const uint32_t cover = s.at + t_.u16(s.at + 2);
      const uint32_t n16 = t_.u16(cover + 2), step = t_.u16(cover) == 1 ? 2 : 6;
      if (n16 == 0) continue;
      const uint16_t least = t_.u16(cover + 4), most = t_.u16(cover + 4 + step * (n16 - 1) + (step == 6 ? 2 : 0));
      out.parts_.push_back({s.at, cover, t_.u16(s.at), t_.u16(cover), t_.u16(cover + 2), 0, t_.u16(s.at + 4), least, most, lookup});
    }
  }
  return out;
}

bool TtfSwap::operator==(const TtfSwap& o) const {
  return parts_.size() == o.parts_.size() && std::equal(parts_.begin(), parts_.end(), o.parts_.begin(), [](const Part& a, const Part& b) { return a.at == b.at; });
}

void TtfSwap::mark(TtfPages& t, uint8_t* bits) const {
  for (const Part& p : parts_) {
    for (uint32_t k = 0; k < p.count && !t.failed(); ++k) {
      const uint32_t r = p.cover + 4 + (p.coverFormat == 1 ? 2 : 6) * k;
      const uint32_t first = t.u16(r), last = p.coverFormat == 1 ? first : t.u16(r + 2);
      for (uint32_t g = first; g <= last; ++g) bits[g / 8] |= static_cast<uint8_t>(1u << g % 8);
    }
  }
}

uint16_t TtfSwap::of(TtfPages& t, uint16_t glyph) {
  uint16_t out = 0;
  uint32_t done = UINT32_MAX;
  for (Part& p : parts_) {
    if (p.lookup == done || glyph < p.least || glyph > p.most) continue;
    const uint32_t step = p.coverFormat == 1 ? 2 : 6;
    int32_t index = -1;
    uint32_t lo = 0, hi = p.count, mid = p.last;
    for (uint32_t tries = 0; lo < hi; ++tries) {
      const uint32_t r = p.cover + 4 + step * mid;
      const uint16_t first = t.u16(r), last = p.coverFormat == 1 ? first : t.u16(r + 2);
      if (glyph < first) {
        hi = mid;
      } else if (glyph > last) {
        lo = mid + 1;
      } else {
        index = p.coverFormat == 1 ? static_cast<int32_t>(mid) : t.u16(r + 4) + glyph - first;
        break;
      }
      // The neighbours first, then halves.
      mid = tries < 2 ? (glyph < first ? hi - 1 : lo) : (lo + hi) / 2;
      if (lo >= hi) break;
      mid = std::min(std::max(mid, lo), hi - 1);
    }
    if (p.count > 0) p.last = static_cast<uint16_t>(std::min<uint32_t>(index >= 0 ? mid : lo, p.count - 1u));
    if (index < 0) continue;
    done = p.lookup;
    if (p.format == 1) out = static_cast<uint16_t>(glyph + p.values);
    else if (static_cast<uint32_t>(index) < p.values) out = t.u16(p.at + 6 + 2 * static_cast<uint32_t>(index));
    glyph = out != 0 ? out : glyph;
  }
  return out;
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
