#include "CpFont.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if !defined(ARDUINO)
#include <dirent.h>
#endif

namespace xo {

namespace {

// A two-way set: returns the way that holds `match`, or the way to replace
// (the less recently used one) with *hit = false.
// Glyph records read together on a glyph-cache miss (16 B each).
constexpr uint32_t kRecordBlock = 16;

template <typename Slot, typename Match>
Slot& wayOf(std::vector<Slot>& cache, uint32_t hash, Match match, bool* hit, bool touch = true) {
  const size_t set = (hash % (cache.size() / 2)) * 2;
  Slot& a = cache[set];
  Slot& b = cache[set + 1];
  if (!touch) {  // look only: the matching way, else the less recently used one
    *hit = match(a) || match(b);
    return match(a) ? a : match(b) ? b : (a.recent ? b : a);
  }
  if (match(a)) {
    *hit = true;
    a.recent = true;
    b.recent = false;
    return a;
  }
  if (match(b)) {
    *hit = true;
    b.recent = true;
    a.recent = false;
    return b;
  }
  *hit = false;
  Slot& victim = a.recent ? b : a;
  (a.recent ? a : b).recent = false;
  victim.recent = true;
  return victim;
}

// The same with 4 ways and "not recently used" replacement: a hit marks
// its way; the victim is the first unmarked way, and when all four are
// marked, the marks are cleared first. Fewer conflict misses than 2 ways
// at the same size (Vietnamese text uses about 650 glyph keys).
template <typename Slot, typename Match>
Slot& way4Of(std::vector<Slot>& cache, uint32_t hash, Match match, bool* hit) {
  Slot* set = &cache[(hash % (cache.size() / 4)) * 4];
  for (int w = 0; w < 4; ++w) {
    if (match(set[w])) {
      *hit = true;
      set[w].recent = true;
      return set[w];
    }
  }
  *hit = false;
  for (int w = 0; w < 4; ++w) {
    if (!set[w].recent) {
      set[w].recent = true;
      return set[w];
    }
  }
  for (int w = 1; w < 4; ++w) set[w].recent = false;
  return set[0];
}

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
int16_t rds16(const uint8_t* p) { return static_cast<int16_t>(rd16(p)); }
uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

// 2-bit levels to 8-bit coverage. The values round-trip through the
// simulator's 4-level quantization (thresholds 3, 6, 10 on 4-bit coverage).
constexpr uint8_t kCoverage[4] = {0, 80, 144, 255};

uint32_t mix(uint32_t h) {
  h ^= h >> 16;
  h *= 0x7feb352du;
  h ^= h >> 15;
  return h;
}

}  // namespace

// One style of one size file. The header fields are always present; the
// tables are loaded the first time layout or render uses the style.
struct CpFamily::Style {
  bool present = false;
  bool loaded = false;
  uint32_t lastUse = 0;
  uint32_t intervalCount = 0;
  uint32_t glyphCount = 0;
  uint8_t advanceY = 0;
  int16_t ascender = 0;
  int16_t descender = 0;
  uint16_t kernLeftCount = 0;
  uint16_t kernRightCount = 0;
  uint8_t leftClasses = 0;
  uint8_t rightClasses = 0;
  uint8_t ligatureCount = 0;
  // File offsets.
  uint32_t intervalsAt = 0, glyphsAt = 0, kernLeftAt = 0, kernRightAt = 0, matrixAt = 0, ligaturesAt = 0,
           bitmapsAt = 0;
  // In RAM once loaded: the character and ligature tables (shared with the
  // other sizes that have the same tables) and the kerning classes.
  SharedTables* tables = nullptr;
  // Kerning classes: a dense table for codepoints below kDense (Latin and
  // Vietnamese base letters) and for the Vietnamese toned letters
  // (U+1EA0-U+1EFF, at kDense + cp - kViet0); others are looked up in the
  // file (a binary search, about 8 reads).
  static constexpr uint32_t kDense = 0x250;
  static constexpr uint32_t kViet0 = 0x1EA0;
  static constexpr uint32_t kVietN = 0x60;
  static int32_t denseIndex(uint32_t cp) {
    if (cp < kDense) return static_cast<int32_t>(cp);
    if (cp - kViet0 < kVietN) return static_cast<int32_t>(kDense + cp - kViet0);
    return -1;
  }
  std::vector<uint8_t> leftDense;
  std::vector<uint8_t> rightDense;
  // Advances (1/16 px) of the dense codepoints, filled on first use, so
  // layout needs no glyph record for Latin and Vietnamese text.
  // kNoAdvance: not looked up yet; kMissing: no glyph.
  static constexpr int16_t kNoAdvance = INT16_MIN;
  static constexpr int16_t kMissing = INT16_MIN + 1;
  std::vector<int16_t> advances;
  int32_t glyphIndex(uint32_t cp) const;


};

// The character table in RAM: 8 B per interval (start and end as 24-bit
// codepoints, the first glyph index as 16 bits) when the font allows it,
// else the file's 12 B entries; and the ligatures (8 B each).
struct CpFamily::SharedTables {
  uint32_t hash = 0;  // of the file bytes, to find equal tables
  uint32_t intervalCount = 0;
  uint8_t ligatureCount = 0;
  uint8_t entry = 12;
  uint32_t refs = 0;
  std::vector<uint8_t> intervals;
  std::vector<uint8_t> ligatures;
};

int32_t CpFamily::Style::glyphIndex(uint32_t cp) const {
  const SharedTables* t = tables;
  if (t == nullptr) return -1;
  uint32_t lo = 0, hi = t->intervalCount;
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    const uint8_t* iv = t->intervals.data() + mid * t->entry;
    uint32_t start, end, first;
    if (t->entry == 8) {
      start = iv[0] | iv[1] << 8 | iv[2] << 16;
      end = iv[3] | iv[4] << 8 | iv[5] << 16;
      first = rd16(iv + 6);
    } else {
      start = rd32(iv);
      end = rd32(iv + 4);
      first = rd32(iv + 8);
    }
    if (cp < start) {
      hi = mid;
    } else if (cp > end) {
      lo = mid + 1;
    } else {
      const uint32_t index = first + (cp - start);
      return index < glyphCount ? static_cast<int32_t>(index) : -1;
    }
  }
  return -1;
}

void CpFamily::releaseTables(Style& s) {
  SharedTables* t = s.tables;
  s.tables = nullptr;
  if (t == nullptr || --t->refs > 0) return;
  for (size_t i = 0; i < shared_.size(); ++i) {
    if (shared_[i].get() == t) {
      shared_.erase(shared_.begin() + static_cast<std::ptrdiff_t>(i));
      return;
    }
  }
}

struct CpFamily::SizeFile {
  std::unique_ptr<FontFileSource> file;
  uint8_t id = 0;
  int pt = 0;
  int px = 0;  // pt at 150 DPI
  uint16_t flags = 0;
  Style styles[4];
  mutable bool open = true;      // the file handle is open (addFile opened it)
  mutable uint32_t lastRead = 0;
};

// At most this many font files keep an open handle (about 0.6 KB each on
// the X4); a book reads 3-4 sizes, the family has 12.
constexpr uint32_t kMaxOpenFontFiles = 4;

bool CpFamily::read(const SizeFile& f, uint32_t offset, void* dst, uint32_t len) {
  ++stats_.reads;
  f.lastRead = ++readClock_;
  if (!f.open) {
    f.open = true;
    uint32_t open = 0;
    const SizeFile* oldest = nullptr;
    for (const auto& other : files_) {
      if (!other->open) continue;
      ++open;
      if (other.get() != &f && (oldest == nullptr || other->lastRead < oldest->lastRead)) oldest = other.get();
    }
    if (open > kMaxOpenFontFiles && oldest != nullptr) {
      oldest->file->release();
      oldest->open = false;
    }
  }
  return f.file->readAt(offset, dst, len) == static_cast<int32_t>(len);
}

void CpFamily::releaseStyles() {
  for (auto& f : files_) {
    for (auto& s : f->styles) {
      if (!s.loaded) continue;
      s.loaded = false;
      releaseTables(s);
      std::vector<uint8_t>().swap(s.leftDense);
      std::vector<uint8_t>().swap(s.rightDense);
      std::vector<int16_t>().swap(s.advances);
    }
  }
}

void CpFamily::releaseFiles() {
  for (auto& f : files_) {
    f->file->release();
    f->open = false;
  }
}

uint8_t CpFamily::resolveStyle(const SizeFile& f, uint8_t style) const {
  style &= 3;
  if (f.styles[style].present) return style;
  if ((style & 2) && f.styles[2].present) return 2;
  if ((style & 1) && f.styles[1].present) return 1;
  return 0;
}

CpFamily::Style* CpFamily::styleTables(const SizeFile& f, uint8_t style) {
  Style& s = const_cast<SizeFile&>(f).styles[resolveStyle(f, style)];
  if (!s.present) return nullptr;
  s.lastUse = ++useClock_;
  if (s.loaded) return &s;
  // Unload the least recently used style when the limit is reached.
  uint32_t loaded = 0;
  Style* oldest = nullptr;
  for (auto& file : files_) {
    for (auto& other : file->styles) {
      if (!other.loaded) continue;
      ++loaded;
      if (oldest == nullptr || other.lastUse < oldest->lastUse) oldest = &other;
    }
  }
  if (loaded >= kMaxLoadedStyles && oldest != nullptr) {
    oldest->loaded = false;
    releaseTables(*oldest);
    std::vector<int16_t>().swap(oldest->advances);
    std::vector<uint8_t>().swap(oldest->leftDense);
    std::vector<uint8_t>().swap(oldest->rightDense);
  }
  s.loaded = true;
  ++stats_.styleLoads;
  // Character and ligature tables: hash the file bytes in chunks, then use
  // an equal table already in RAM, or read a new one.
  bool ok = true;
  uint8_t chunk[3 * 64];
  {
    uint32_t h = 2166136261u;
    const auto hashRange = [&](uint32_t at, uint32_t len) {
      for (uint32_t done = 0; done < len && ok;) {
        const uint32_t n = len - done < sizeof(chunk) ? len - done : static_cast<uint32_t>(sizeof(chunk));
        ok = read(f, at + done, chunk, n);
        for (uint32_t k = 0; k < n && ok; ++k) h = (h ^ chunk[k]) * 16777619u;
        done += n;
      }
    };
    hashRange(s.intervalsAt, s.intervalCount * 12);
    hashRange(s.ligaturesAt, s.ligatureCount * 8u);
    SharedTables* found = nullptr;
    for (auto& t : shared_) {
      if (t->hash == h && t->intervalCount == s.intervalCount && t->ligatureCount == s.ligatureCount) found = t.get();
    }
    if (found == nullptr && ok) {
      auto t = std::make_unique<SharedTables>();
      t->hash = h;
      t->intervalCount = s.intervalCount;
      t->ligatureCount = s.ligatureCount;
      t->entry = s.glyphCount <= 0x10000 ? 8 : 12;
      t->intervals.resize(static_cast<size_t>(s.intervalCount) * t->entry);
      // Read and convert in chunks of 16 intervals.
      for (uint32_t i = 0; i < s.intervalCount && ok; i += 16) {
        const uint32_t n = s.intervalCount - i < 16 ? s.intervalCount - i : 16;
        ok = read(f, s.intervalsAt + i * 12, chunk, n * 12);
        for (uint32_t k = 0; k < n && ok; ++k) {
          const uint8_t* src = chunk + k * 12;
          uint8_t* dst = t->intervals.data() + static_cast<size_t>(i + k) * t->entry;
          if (t->entry == 12) {
            memcpy(dst, src, 12);
          } else if (rd32(src) > 0xFFFFFF || rd32(src + 4) > 0xFFFFFF || rd32(src + 8) > 0xFFFF) {
            ok = false;  // cannot happen with glyphCount <= 0x10000 and Unicode codepoints
          } else {
            memcpy(dst, src, 3);
            memcpy(dst + 3, src + 4, 3);
            memcpy(dst + 6, src + 8, 2);
          }
        }
      }
      t->ligatures.resize(s.ligatureCount * 8u);
      if (ok && !t->ligatures.empty()) {
        ok = read(f, s.ligaturesAt, t->ligatures.data(), static_cast<uint32_t>(t->ligatures.size()));
      }
      if (ok) {
        shared_.push_back(std::move(t));
        found = shared_.back().get();
      }
    }
    if (found != nullptr) {
      ++found->refs;
      s.tables = found;
    }
  }
  // Dense class tables: read each class table in chunks, keep the low
  // codepoints and the Vietnamese toned letters.
  s.leftDense.assign(Style::kDense + Style::kVietN, 0);
  s.rightDense.assign(Style::kDense + Style::kVietN, 0);
  for (int side = 0; side < 2 && ok; ++side) {
    const uint32_t at = side == 0 ? s.kernLeftAt : s.kernRightAt;
    const uint32_t count = side == 0 ? s.kernLeftCount : s.kernRightCount;
    std::vector<uint8_t>& dense = side == 0 ? s.leftDense : s.rightDense;
    for (uint32_t i = 0; i < count && ok; i += 64) {
      const uint32_t n = count - i < 64 ? count - i : 64;
      ok = read(f, at + i * 3, chunk, n * 3);
      bool past = false;
      for (uint32_t k = 0; k < n && ok; ++k) {
        const uint16_t cp = rd16(chunk + k * 3);
        if (cp >= Style::kViet0 + Style::kVietN) {
          past = true;
          break;
        }
        const int32_t at = Style::denseIndex(cp);
        if (at >= 0) dense[static_cast<size_t>(at)] = chunk[k * 3 + 2];
      }
      if (past) break;  // the table is sorted
    }
  }
  if (!ok) {
    releaseTables(s);
    s.intervalCount = 0;
    s.kernLeftCount = s.kernRightCount = 0;
    s.leftClasses = s.rightClasses = 0;
    s.ligatureCount = 0;
  }
  return &s;
}

bool CpFamily::advance16(const SizeFile& f, uint8_t style, uint32_t cp, int16_t* out) {
  Style* s = styleTables(f, resolveStyle(f, style));
  const int32_t at = Style::denseIndex(cp);
  if (s != nullptr && at >= 0) {
    if (s->advances.empty()) s->advances.assign(Style::kDense + Style::kVietN, Style::kNoAdvance);
    int16_t& a = s->advances[static_cast<size_t>(at)];
    if (a == Style::kNoAdvance) {
      const uint8_t* g = glyphRecord(f, style, cp);
      a = g != nullptr ? static_cast<int16_t>(rd16(g + 2)) : Style::kMissing;
    }
    if (a == Style::kMissing) return false;
    *out = a;
    return true;
  }
  const uint8_t* g = glyphRecord(f, style, cp);
  if (g == nullptr) return false;
  *out = static_cast<int16_t>(rd16(g + 2));
  return true;
}

const uint8_t* CpFamily::glyphRecord(const SizeFile& f, uint8_t style, uint32_t cp) {
  const uint8_t id = resolveStyle(f, style);
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(id) << 24 | (cp & 0xFFFFFF);
  bool hit = false;
  GlyphSlot& slot = way4Of(glyphCache_, mix(key ^ (key & 0x1FFFFF) * 0x9E3779B1u), [&](const GlyphSlot& s) { return s.key == key; }, &hit);
  if (hit) {
    ++stats_.glyphHits;
    return slot.present ? slot.record : nullptr;
  }
  ++stats_.glyphMisses;
  slot.key = key;
  slot.present = false;
  Style* s = styleTables(f, id);
  if (s == nullptr) return nullptr;
  const int32_t index = s->glyphIndex(cp);
  if (index < 0) return nullptr;
  // Records are read in aligned blocks of kRecordBlock (neighbouring
  // codepoints, which text uses together); the last few blocks stay in a
  // small block cache, so most misses need no file read.
  const uint32_t first = static_cast<uint32_t>(index) & ~(kRecordBlock - 1);
  const uint32_t blockKey = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(id) << 24 | first;
  RecordBlock* b = nullptr;
  for (RecordBlock& rb : recordBlocks_) {
    if (rb.valid && rb.key == blockKey) b = &rb;
  }
  if (b == nullptr) {
    b = &recordBlocks_[nextRecordBlock_];
    nextRecordBlock_ = (nextRecordBlock_ + 1) % kRecordBlocks;
    uint32_t count = kRecordBlock;
    if (first + count > s->glyphCount) count = s->glyphCount - first;
    b->valid = read(f, s->glyphsAt + first * 16, b->data, count * 16);
    b->key = blockKey;
    if (!b->valid) return nullptr;
  } else {
    ++stats_.recordBlockHits;
  }
  memcpy(slot.record, b->data + (static_cast<uint32_t>(index) - first) * 16, 16);
  slot.present = true;
  return slot.record;
}

int8_t CpFamily::kern(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right) {
  Style* s = styleTables(f, style);
  if (s == nullptr || s->leftClasses == 0 || s->rightClasses == 0) return 0;
  const uint8_t l = kernClass(f, *s, true, left);
  const uint8_t r = kernClass(f, *s, false, right);
  if (l == 0 || r == 0) return 0;
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24 |
                       static_cast<uint32_t>(l) << 8 | r;
  const uint32_t pair = static_cast<uint32_t>(l) << 8 | r, styleId = resolveStyle(f, style), fileId = f.id & 31u;
  bool hit = false;
  KernSlot& slot = way4Of(kernCache_, mix(key), [&](const KernSlot& s) {
    return s.pair == pair && s.style == styleId && s.file == fileId;
  }, &hit);
  if (hit) {
    ++stats_.kernHits;
    return slot.value;
  }
  ++stats_.kernMisses;
  int8_t v = 0;
  if (!read(f, s->matrixAt + static_cast<uint32_t>(l - 1) * s->rightClasses + (r - 1), &v, 1)) v = 0;
  slot.pair = pair;
  slot.style = styleId;
  slot.file = fileId;
  slot.value = v;
  return v;
}

// The kerning class of a codepoint: the dense table for low codepoints, a
// binary search in the file for the others (3-byte entries, sorted).
uint8_t CpFamily::kernClass(const SizeFile& f, const Style& s, bool left, uint32_t cp) {
  const int32_t dense = Style::denseIndex(cp);
  if (dense >= 0) return (left ? s.leftDense : s.rightDense)[static_cast<size_t>(dense)];
  if (cp > 0xFFFF) return 0;
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(&s - f.styles) << 24 |
                       (left ? 1u : 0u) << 23;
  bool hit = false;
  ClassSlot& slot = wayOf(classCache_, mix(key ^ cp * 0x9E3779B1u), [&](const ClassSlot& c) {
    return c.key == key && c.cp == cp;
  }, &hit);
  if (hit) return slot.cls;
  slot.key = key;
  slot.cp = cp;
  slot.cls = 0;
  const uint32_t at = left ? s.kernLeftAt : s.kernRightAt;
  uint32_t lo = 0, hi = left ? s.kernLeftCount : s.kernRightCount;
  uint8_t e[3];
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (!read(f, at + mid * 3, e, 3)) return 0;
    const uint16_t c = rd16(e);
    if (c < cp) lo = mid + 1;
    else if (c > cp) hi = mid;
    else {
      slot.cls = e[2];
      return e[2];
    }
  }
  return 0;
}

const uint8_t* CpFamily::bitmap(const SizeFile& f, uint8_t style, const uint8_t* record) {
  const uint16_t len = rd16(record + 8);
  if (len == 0) return nullptr;
  Style* s = styleTables(f, style);
  if (s == nullptr) return nullptr;
  const uint32_t dataOffset = rd32(record + 12);
  const uint32_t key = mix(static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24) ^
                       dataOffset;
  BitmapSlot& slot = bitmapIndex_[mix(key) % kBitmapIndexSlots];
  // Valid while the ring has not written over it since it was stored.
  if (slot.key == key && slot.len == len && ringHead_ - slot.start <= kBitmapBytes - len) {
    ++stats_.bitmapHits;
    const uint32_t at = slot.start % kBitmapBytes;
    if (at + len <= kBitmapBytes) return bitmapRing_.data() + at;
  }
  ++stats_.bitmapMisses;
  if (len > kBitmapBytes / 4) {  // too big to cache: read into scratch
    bitmapScratch_.resize(len);
    return read(f, s->bitmapsAt + dataOffset, bitmapScratch_.data(), len) ? bitmapScratch_.data() : nullptr;
  }
  if (ringHead_ % kBitmapBytes + len > kBitmapBytes) ringHead_ += kBitmapBytes - ringHead_ % kBitmapBytes;
  const uint32_t at = ringHead_ % kBitmapBytes;
  if (!read(f, s->bitmapsAt + dataOffset, bitmapRing_.data() + at, len)) return nullptr;
  slot.key = key;
  slot.start = ringHead_;
  slot.len = len;
  ringHead_ += len;
  return bitmapRing_.data() + at;
}

namespace {
void unpack2bit(const uint8_t* src, uint32_t count, uint8_t* dst) {
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t level = (src[i >> 2] >> (6 - 2 * (i & 3))) & 3;  // MSB first, rows packed together
    dst[i] = kCoverage[level];
  }
}
}  // namespace

const uint8_t* CpFamily::levelCoverage() { return kCoverage; }

// The page store holds each glyph of the page packed at 2 bits per pixel,
// as in the file (4 times smaller than 8-bit coverage), so a page of
// Vietnamese or other scripts fits. Every pass after the first draws it
// from the store through the draw list, with no font lookup.
const uint8_t* CpFamily::pageGlyph(const SizeFile& f, uint8_t style, const uint8_t* record) {
  if (pageIndex_ == nullptr) return nullptr;
  const uint32_t size = static_cast<uint32_t>(record[0]) * record[1];
  if (size == 0) return nullptr;
  const uint32_t bytes = (size + 3) / 4;
  const uint32_t key =
      mix(static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24) ^ rd32(record + 12);
  uint32_t i = mix(key) % kPageSlots;
  for (uint32_t probe = 0; probe < kPageSlots; ++probe, i = (i + 1) % kPageSlots) {
    PageSlot& ps = pageIndex_[i];
    if (ps.len == 0) {
      if (pageUsed_ + bytes > pageDataCap_) return nullptr;
      const uint8_t* packed = bitmap(f, style, record);
      if (packed == nullptr) return nullptr;
      memcpy(pageData_ + pageUsed_, packed, bytes);
      ps.key = key;
      ps.offset = static_cast<uint16_t>(pageUsed_);
      ps.len = static_cast<uint16_t>(size);
      pageUsed_ += bytes;
      ++pageKeys_;
      return pageData_ + ps.offset;
    }
    if (ps.key == key && ps.len == size) {
      ++stats_.bitmapHits;
      return pageData_ + ps.offset;
    }
  }
  return nullptr;
}

void CpFamily::beginPageGlyphs(uint8_t* buf, size_t cap, bool keep, uint8_t* wants, size_t wantsBytes) {
  const size_t indexBytes = kPageSlots * sizeof(PageSlot);
  if (buf == nullptr || cap < indexBytes + 1024) {
    endPageGlyphs();
    keptBuf_ = nullptr;
    return;
  }
  pageIndex_ = reinterpret_cast<PageSlot*>(buf);
  pageData_ = buf + indexBytes;
  pageCap_ = cap - indexBytes < 0xFFFF ? cap - indexBytes : 0xFFFF;  // 16-bit offsets
  pageDataCap_ = pageCap_;
  wants_ = wants;
  wantsBytes_ = wantsBytes;
  if (keep && keptBuf_ == buf && keptCap_ == cap && keptUsed_ <= pageCap_ * 3 / 4 && keptKeys_ <= kPageSlots * 3 / 4) {
    pageUsed_ = keptUsed_;
    pageKeys_ = keptKeys_;
  } else {
    memset(pageIndex_, 0, indexBytes);
    pageUsed_ = 0;
    pageKeys_ = 0;
  }
  keptBuf_ = keep ? buf : nullptr;
  keptCap_ = cap;
}

bool CpFamily::inPageStoreIndex(uint32_t key, uint32_t size) const {
  uint32_t i = mix(key) % kPageSlots;
  for (uint32_t probe = 0; probe < kPageSlots; ++probe, i = (i + 1) % kPageSlots) {
    const PageSlot& ps = pageIndex_[i];
    if (ps.len == 0) return false;
    if (ps.key == key && ps.len == size) return true;
  }
  return false;
}

void CpFamily::prewarmPage(const freeink::book::Page& page) {
  if (pageIndex_ == nullptr) return;
  // Requests at the end of the store, the bitmaps at its start.
  struct Want {
    uint32_t key;
    uint32_t at;  // absolute file offset
    uint16_t len;  // packed bytes
    uint8_t file;
    uint8_t w, h;
  };
  size_t maxWants = 512;
  Want* wants = nullptr;
  size_t dataCap = pageCap_;
  if (wants_ != nullptr) {  // a separate list: the kept glyphs stay intact
    maxWants = wantsBytes_ / sizeof(Want);
    wants = reinterpret_cast<Want*>(wants_);
  } else {
    if (pageCap_ < maxWants * sizeof(Want) + 4096) return;
    wants = reinterpret_cast<Want*>(pageData_ + pageCap_ - maxWants * sizeof(Want));
    dataCap = pageCap_ - maxWants * sizeof(Want);
  }
  pageDataCap_ = dataCap;  // while the requests sit at the end of the store
  size_t n = 0;
  for (uint16_t r = 0; r < page.runCount && n < maxWants; ++r) {
    const freeink::book::PageTextRun& run = page.runs[r];
    const SizeFile* f = pick(run.sizePx);
    if (f == nullptr) continue;
    const uint8_t style = resolveStyle(*f, run.styleFlags & 3);
    Style* s = styleTables(*f, style);
    if (s == nullptr) continue;
    for (uint32_t i = 0; i < run.len && n < maxWants;) {
      const auto* u = reinterpret_cast<const uint8_t*>(run.text + i);
      uint32_t cp = u[0];
      uint32_t k = 1;
      if (u[0] >= 0xF0 && i + 3 < run.len) {
        cp = (u[0] & 0x07u) << 18 | (u[1] & 0x3Fu) << 12 | (u[2] & 0x3Fu) << 6 | (u[3] & 0x3Fu);
        k = 4;
      } else if (u[0] >= 0xE0 && i + 2 < run.len) {
        cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
        k = 3;
      } else if (u[0] >= 0xC0 && i + 1 < run.len) {
        cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
        k = 2;
      }
      i += k;
      const uint8_t* g = glyphRecord(*f, style, cp);
      if (g == nullptr) continue;
      const uint16_t len = rd16(g + 8);
      if (len == 0) continue;
      const uint32_t dataOffset = rd32(g + 12);
      const uint32_t key =
          mix(static_cast<uint32_t>(f->id) << 26 | static_cast<uint32_t>(style) << 24) ^ dataOffset;
      bool dup = inPageStoreIndex(key, static_cast<uint32_t>(g[0]) * g[1]);  // kept from an earlier page
      for (size_t w = 0; w < n && !dup; ++w) dup = wants[w].key == key && wants[w].len == len;
      if (!dup) wants[n++] = {key, s->bitmapsAt + dataOffset, len, f->id, g[0], g[1]};
    }
  }
  std::sort(wants, wants + n, [](const Want& a, const Want& b) {
    return a.file != b.file ? a.file < b.file : a.at < b.at;
  });
  // Join bitmaps less than 256 bytes apart, up to 2 KB, into one read.
  uint8_t chunk[2048];
  size_t i = 0;
  while (i < n) {
    size_t j = i + 1;
    while (j < n && wants[j].file == wants[i].file && wants[j].at >= wants[j - 1].at &&
           wants[j].at - (wants[j - 1].at + wants[j - 1].len) < 256 && wants[j].at + wants[j].len - wants[i].at <= sizeof(chunk)) {
      ++j;
    }
    const uint32_t start = wants[i].at;
    const uint32_t end = wants[j - 1].at + wants[j - 1].len;
    const SizeFile* f = nullptr;
    for (const auto& file : files_) {
      if (file->id == wants[i].file) f = file.get();
    }
    if (f == nullptr || end - start > sizeof(chunk) || !read(*f, start, chunk, end - start)) {
      i = j;
      continue;
    }
    for (size_t w = i; w < j; ++w) {
      // Insert into the page index, like a miss in bitmap().
      uint32_t slot = mix(wants[w].key) % kPageSlots;
      for (uint32_t probe = 0; probe < kPageSlots; ++probe, slot = (slot + 1) % kPageSlots) {
        PageSlot& ps = pageIndex_[slot];
        const uint32_t size = static_cast<uint32_t>(wants[w].w) * wants[w].h;
        if (ps.len == 0) {
          const uint32_t bytes = (size + 3) / 4;
          if (pageUsed_ + bytes > dataCap) break;
          memcpy(pageData_ + pageUsed_, chunk + (wants[w].at - start), bytes);
          ps.key = wants[w].key;
          ps.offset = static_cast<uint16_t>(pageUsed_);
          ps.len = static_cast<uint16_t>(size);
          pageUsed_ += bytes;
          ++pageKeys_;
          break;
        }
        if (ps.key == wants[w].key && ps.len == size) break;
      }
    }
    i = j;
  }
  pageDataCap_ = pageCap_;  // the request list is no longer needed
}

void CpFamily::endPageGlyphs() {
  keptUsed_ = pageUsed_;
  keptKeys_ = pageKeys_;
  wants_ = nullptr;
  pageIndex_ = nullptr;
  pageData_ = nullptr;
  pageCap_ = 0;
  pageUsed_ = 0;
}

uint32_t CpFamily::ligature(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right) {
  if (left > 0xFFFF || right > 0xFFFF) return 0;
  Style* s = styleTables(f, style);
  if (s == nullptr) return 0;
  const uint32_t key = left << 16 | right;
  for (uint8_t i = 0; i < s->ligatureCount; ++i) {
    if (s->tables == nullptr) return 0;
    if (rd32(s->tables->ligatures.data() + i * 8) == key) return rd32(s->tables->ligatures.data() + i * 8 + 4);
  }
  return 0;
}

class CpFamily::Face : public freeink::font::RasterFont {
 public:
  Face(CpFamily* family, uint8_t style) : family_(family), style_(style) {}

  bool hasGlyph(uint32_t codepoint) const override {
    const SizeFile* f = family_->pick(28);
    if (f == nullptr) return false;
    // The character table answers this; no glyph record is read.
    const Style* s = family_->styleTables(*f, style_);
    return s != nullptr && s->glyphIndex(codepoint) >= 0;
  }
  int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t) override {
    const SizeFile* f = family_->pick(sizePx);
    int16_t a = 0;
    return f != nullptr && family_->advance16(*f, style_, codepoint, &a) ? static_cast<int16_t>((a + 8) >> 4) : 0;
  }
  int16_t lineHeight(uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? f->styles[family_->resolveStyle(*f, style_)].advanceY : static_cast<int16_t>(sizePx);
  }
  int16_t ascent(uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? f->styles[family_->resolveStyle(*f, style_)].ascender : static_cast<int16_t>(sizePx);
  }
  uint32_t ligature(uint32_t left, uint32_t right, uint8_t) override {
    const SizeFile* f = family_->pick(28);
    return f != nullptr ? family_->ligature(*f, style_, left, right) : 0;
  }
  int16_t kerning(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t) override {
    const SizeFile* f = family_->pick(sizePx);
    if (f == nullptr) return 0;
    const int v = family_->kern(*f, style_, left, right);  // 4.4 fixed point
    return static_cast<int16_t>(v >= 0 ? (v + 8) >> 4 : -((-v + 8) >> 4));
  }
  const freeink::font::GlyphBitmap* rasterize(uint32_t codepoint, uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    if (f == nullptr) return nullptr;
    const uint8_t* g = family_->glyphRecord(*f, style_, codepoint);
    if (g == nullptr) return nullptr;
    uint8_t record[16];
    memcpy(record, g, 16);  // the cache slot may move on the bitmap read
    const uint16_t w = record[0], h = record[1];
    // Packed, from the page store (then the draw list can keep it), else
    // from the bitmap cache. Unpacked here for this one draw.
    const uint8_t* packed = family_->pageGlyph(*f, style_, record);
    const uint8_t* stored = packed;
    if (packed == nullptr && w && h) packed = family_->bitmap(*f, style_, record);
    pixels_.assign(static_cast<size_t>(w) * h, 0);
    if (packed != nullptr) unpack2bit(packed, static_cast<uint32_t>(w) * h, pixels_.data());
    bitmap_.pixels = pixels_.data();
    family_->lastPixels_ = pixels_.data();
    family_->lastPacked_ = stored;
    bitmap_.width = w;
    bitmap_.height = h;
    bitmap_.xoff = rds16(record + 4);
    bitmap_.yoff = static_cast<int16_t>(-rds16(record + 6));
    bitmap_.advance = static_cast<int16_t>((rd16(record + 2) + 8) >> 4);
    return &bitmap_;
  }

 private:
  CpFamily* family_;
  uint8_t style_;
  std::vector<uint8_t> pixels_;
  freeink::font::GlyphBitmap bitmap_{};
};

class CpFamily::Fine : public freeink::book::FineMetrics {
 public:
  explicit Fine(CpFamily* family) : family_(family) {}
  int32_t advance16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    int16_t a = 0;
    return f != nullptr && family_->advance16(*f, styleFlags & 3, codepoint, &a) ? a : 0;  // 1/16 px
  }
  int32_t kerning16(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? family_->kern(*f, styleFlags & 3, left, right) : 0;  // 4.4 fixed point = 1/16 px
  }

 private:
  CpFamily* family_;
};

CpFamily::CpFamily() {
  glyphCache_.assign(kGlyphCacheSlots, GlyphSlot{0xFFFFFFFFu, {}, false, false});
  kernCache_.assign(kKernCacheSlots, KernSlot{0, 0, 0, 0, 0});
  classCache_.assign(kClassCacheSlots, ClassSlot{0xFFFFFFFFu, 0, 0, false});
  bitmapRing_.assign(kBitmapBytes, 0);
  bitmapIndex_.assign(kBitmapIndexSlots, BitmapSlot{0xFFFFFFFFu, 0, 0});
}
CpFamily::~CpFamily() = default;

bool CpFamily::addFile(const std::string& name, std::unique_ptr<FontFileSource> file) {
  if (file == nullptr || files_.size() >= 32) return false;
  auto f = std::make_unique<SizeFile>();
  uint8_t head[32];
  if (file->readAt(0, head, 32) != 32 || memcmp(head, "CPFONT\0\0", 8) != 0 || rd16(head + 8) != 4) return false;
  f->flags = rd16(head + 10);
  const uint8_t styleCount = head[12];
  const size_t underscore = name.find_last_of('_');
  f->pt = underscore == std::string::npos ? 0 : atoi(name.c_str() + underscore + 1);
  f->px = (f->pt * 150 + 36) / 72;
  for (uint8_t s = 0; s < styleCount && s < 4; ++s) {
    uint8_t t[32];
    if (file->readAt(32 + s * 32, t, 32) != 32) return false;
    const uint8_t id = t[0];
    if (id > 3) continue;
    Style& st = f->styles[id];
    st.present = true;
    st.intervalCount = rd32(t + 4);
    st.glyphCount = rd32(t + 8);
    st.advanceY = t[12];
    st.ascender = rds16(t + 13);
    st.descender = rds16(t + 15);
    st.kernLeftCount = rd16(t + 17);
    st.kernRightCount = rd16(t + 19);
    st.leftClasses = t[21];
    st.rightClasses = t[22];
    st.ligatureCount = t[23];
    uint32_t q = rd32(t + 24);
    st.intervalsAt = q;
    q += st.intervalCount * 12;
    st.glyphsAt = q;
    q += st.glyphCount * 16;
    st.kernLeftAt = q;
    q += st.kernLeftCount * 3u;
    st.kernRightAt = q;
    q += st.kernRightCount * 3u;
    st.matrixAt = q;
    q += static_cast<uint32_t>(st.leftClasses) * st.rightClasses;
    st.ligaturesAt = q;
    q += st.ligatureCount * 8u;
    st.bitmapsAt = q;
  }
  if (!f->styles[0].present) return false;
  smallCaps_ = smallCaps_ && (f->flags & 0x0002) != 0;
  fingerprint_ = (fingerprint_ ^ file->size()) * 16777619u;
  fingerprint_ = (fingerprint_ ^ static_cast<uint32_t>(f->pt)) * 16777619u;
  f->file = std::move(file);
  files_.push_back(std::move(f));
  return true;
}

bool CpFamily::finish(std::string* error) {
  if (files_.empty()) {
    if (error != nullptr) *error = "no .cpfont v4 files";
    smallCaps_ = false;
    return false;
  }
  std::sort(files_.begin(), files_.end(), [](const auto& a, const auto& b) { return a->px < b->px; });
  for (size_t i = 0; i < files_.size(); ++i) files_[i]->id = static_cast<uint8_t>(i);
  for (uint8_t s = 0; s < 4; ++s) faces_.push_back(std::make_unique<Face>(this, s));
  return true;
}

#if !defined(ARDUINO)
namespace {
class HostFontFile : public FontFileSource {
 public:
  explicit HostFontFile(FILE* fp) : fp_(fp) {
    fseek(fp_, 0, SEEK_END);
    size_ = static_cast<uint32_t>(ftell(fp_));
  }
  ~HostFontFile() override { fclose(fp_); }
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    if (fseek(fp_, static_cast<long>(offset), SEEK_SET) != 0) return -1;
    return static_cast<int32_t>(fread(dst, 1, len, fp_));
  }
  uint32_t size() const override { return size_; }

 private:
  FILE* fp_;
  uint32_t size_ = 0;
};
}  // namespace

bool CpFamily::loadDir(const std::string& dir, std::string* error) {
  DIR* d = opendir(dir.c_str());
  if (d == nullptr) {
    *error = "cannot open font folder " + dir;
    return false;
  }
  std::vector<std::string> names;
  while (dirent* e = readdir(d)) {
    const std::string n = e->d_name;
    if (n.size() > 7 && n.compare(n.size() - 7, 7, ".cpfont") == 0) names.push_back(n);
  }
  closedir(d);
  std::sort(names.begin(), names.end());
  for (const auto& n : names) {
    FILE* fp = fopen((dir + "/" + n).c_str(), "rb");
    if (fp != nullptr) addFile(n, std::make_unique<HostFontFile>(fp));
  }
  if (!finish(error)) {
    *error = "no .cpfont v4 files in " + dir;
    return false;
  }
  return true;
}
#endif

const CpFamily::SizeFile* CpFamily::pick(uint16_t sizePx) const {
  const SizeFile* best = nullptr;
  for (const auto& f : files_) {
    if (best == nullptr || std::abs(f->px - sizePx) < std::abs(best->px - sizePx)) best = f.get();
  }
  return best;
}

bool CpFamily::hasSizePx(uint16_t sizePx) const {
  for (const auto& f : files_) {
    if (f->px == sizePx) return true;
  }
  return false;
}

freeink::book::FineMetrics* CpFamily::fine() {
  if (!fine_) fine_ = std::make_unique<Fine>(this);
  return fine_.get();
}

freeink::font::RasterFont* CpFamily::face(uint8_t style) {
  return style < faces_.size() ? faces_[style].get() : nullptr;
}

size_t CpFamily::memoryBytes() const {
  size_t n = glyphCache_.size() * sizeof(GlyphSlot) + kernCache_.size() * sizeof(KernSlot) +
             classCache_.size() * sizeof(ClassSlot) + bitmapRing_.size() +
             bitmapIndex_.size() * sizeof(BitmapSlot) + bitmapScratch_.capacity();
  for (const auto& f : files_) {
    n += sizeof(SizeFile);
    for (const auto& s : f->styles) n += s.leftDense.capacity() + s.rightDense.capacity() + s.advances.capacity() * 2;
  }
  for (const auto& t : shared_) n += sizeof(SharedTables) + t->intervals.capacity() + t->ligatures.capacity();
  return n;
}

std::string CpFamily::describe() const {
  if (files_.empty()) return "none";
  char buf[96];
  snprintf(buf, sizeof(buf), "%u sizes, %d-%d pt (%d-%d px)%s", static_cast<unsigned>(files_.size()),
           files_.front()->pt, files_.back()->pt, files_.front()->px, files_.back()->px,
           smallCaps_ ? ", small-caps block" : "");
  return buf;
}

}  // namespace xo
