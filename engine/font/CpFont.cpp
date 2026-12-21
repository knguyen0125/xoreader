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

// Kerning classes and advances of one style of one size file: only layout
// needs them (a cached page has its kerning, the glyph store the advances).
struct CpFamily::LayoutTables {
  // A dense table for codepoints below kDense (Latin and Vietnamese base
  // letters), then the Vietnamese toned letters (U+1EA0-U+1EFF), then
  // dashes and quotes (U+2010-U+2027); others are looked up in the file (a
  // binary search, about 4 reads).
  static constexpr uint32_t kDense = 0x250;
  static constexpr uint32_t kViet0 = 0x1EA0;
  static constexpr uint32_t kVietN = 0x60;
  static constexpr uint32_t kPunct0 = 0x2010;
  static constexpr uint32_t kPunctN = 0x18;
  static constexpr uint32_t kLast = kPunct0 + kPunctN;  // no dense codepoint from here on
  static constexpr uint32_t kCount = kDense + kVietN + kPunctN;
  static int32_t denseIndex(uint32_t cp) {
    if (cp < kDense) return static_cast<int32_t>(cp);
    if (cp - kViet0 < kVietN) return static_cast<int32_t>(kDense + cp - kViet0);
    if (cp - kPunct0 < kPunctN) return static_cast<int32_t>(kDense + kVietN + cp - kPunct0);
    return -1;
  }
  uint8_t left[kCount];
  uint8_t right[kCount];
  // Advances (1/16 px) of the dense codepoints, filled on first use, so
  // layout needs no glyph record for Latin and Vietnamese text.
  // kNoAdvance: not looked up yet; kMissing: no glyph.
  static constexpr int16_t kNoAdvance = INT16_MIN;
  static constexpr int16_t kMissing = INT16_MIN + 1;
  int16_t advances[kCount];
};

// One style of one size file. The header fields are always present (12
// files x 4 styles on the X4, so they are few); the tables are loaded the
// first time layout or drawing uses the style.
struct CpFamily::Style {
  uint32_t base = 0;  // file offset of the style's data (0: the file has no such style)
  uint32_t glyphCount = 0;
  uint32_t lastUse = 0;
  uint32_t tablesHash = 0;  // of the character and ligature tables, once read
  SharedTables* tables = nullptr;          // shared with the sizes that have the same tables
  std::unique_ptr<LayoutTables> layout;    // kerning classes and advances
  uint16_t intervalCount = 0;
  uint16_t kernLeftCount = 0;
  uint16_t kernRightCount = 0;
  int16_t ascender = 0;
  int16_t descender = 0;
  uint8_t advanceY = 0;
  uint8_t leftClasses = 0;
  uint8_t rightClasses = 0;
  uint8_t ligatureCount = 0;
  bool hashed = false;  // tablesHash is known
  bool failed = false;  // the tables could not be read

  bool present() const { return base != 0; }
  uint32_t intervalsAt() const { return base; }
  uint32_t glyphsAt() const { return base + intervalCount * 12u; }
  uint32_t kernLeftAt() const { return glyphsAt() + glyphCount * 16; }
  uint32_t kernRightAt() const { return kernLeftAt() + kernLeftCount * 3u; }
  uint32_t matrixAt() const { return kernRightAt() + kernRightCount * 3u; }
  uint32_t ligaturesAt() const { return matrixAt() + static_cast<uint32_t>(leftClasses) * rightClasses; }
  uint32_t bitmapsAt() const { return ligaturesAt() + ligatureCount * 8u; }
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
  // Quick answers for the questions layout asks for every character: which
  // codepoints below kQuick have a glyph (one bit each), and which low bits
  // a ligature's first codepoint can have.
  static constexpr uint32_t kQuick = 0x500;
  uint32_t quick[kQuick / 32] = {};
  uint32_t ligatureLeft = 0;  // bit (cp & 31)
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

const CpFamily::SharedTables* CpFamily::loadFaceTables(uint8_t style) {
  const SizeFile* f = pick(28);
  const Style* s = f != nullptr ? styleTables(*f, style) : nullptr;
  return faceTables_[style & 3] = s != nullptr ? s->tables : nullptr;
}

void CpFamily::releaseTables(Style& s) {
  for (auto& t : faceTables_) t = nullptr;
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
      releaseTables(s);
      s.layout.reset();
    }
  }
}

void CpFamily::beginLayout() {
  drawOnly_ = false;
  std::vector<GlyphSlot>().swap(glyphCache_);  // the next lookup makes the full cache
}

void CpFamily::endLayout() {
  drawOnly_ = true;
  for (auto& f : files_) {
    for (auto& s : f->styles) s.layout.reset();
  }
  std::vector<GlyphSlot>().swap(glyphCache_);
  std::vector<KernSlot>().swap(kernCache_);
  kernRows_.reset();
  std::vector<ClassSlot>().swap(classCache_);
  std::vector<uint8_t>().swap(bitmapRing_);
  std::vector<BitmapSlot>().swap(bitmapIndex_);
  std::vector<uint8_t>().swap(bitmapScratch_);
}

void CpFamily::releaseFiles() {
  for (auto& f : files_) {
    f->file->release();
    f->open = false;
  }
}

uint8_t CpFamily::resolveStyle(const SizeFile& f, uint8_t style) const {
  style &= 3;
  if (f.styles[style].present()) return style;
  if ((style & 2) && f.styles[2].present()) return 2;
  if ((style & 1) && f.styles[1].present()) return 1;
  return 0;
}

CpFamily::Style* CpFamily::styleTables(const SizeFile& f, uint8_t style) {
  Style& s = const_cast<SizeFile&>(f).styles[resolveStyle(f, style)];
  if (!s.present()) return nullptr;
  if (s.tables != nullptr || s.failed) return &s;
  ++stats_.styleLoads;
  // Character and ligature tables: use equal tables already in RAM (the hash
  // of the file bytes tells; it is read once per style), or read them.
  bool ok = true;
  uint8_t chunk[504];  // 42 intervals or 63 ligatures
  if (!s.hashed) {
    uint32_t h = 2166136261u;
    const auto hashRange = [&](uint32_t at, uint32_t len) {
      for (uint32_t done = 0; done < len && ok;) {
        const uint32_t n = len - done < sizeof(chunk) ? len - done : static_cast<uint32_t>(sizeof(chunk));
        ok = read(f, at + done, chunk, n);
        for (uint32_t k = 0; k < n && ok; ++k) h = (h ^ chunk[k]) * 16777619u;
        done += n;
      }
    };
    hashRange(s.intervalsAt(), s.intervalCount * 12u);
    hashRange(s.ligaturesAt(), s.ligatureCount * 8u);
    s.tablesHash = h;
    s.hashed = ok;
  }
  SharedTables* found = nullptr;
  for (auto& t : shared_) {
    if (t->hash == s.tablesHash && t->intervalCount == s.intervalCount && t->ligatureCount == s.ligatureCount) {
      found = t.get();
    }
  }
  if (found == nullptr && ok) {
    auto t = std::make_unique<SharedTables>();
    t->hash = s.tablesHash;
    t->intervalCount = s.intervalCount;
    t->ligatureCount = s.ligatureCount;
    t->entry = s.glyphCount <= 0x10000 ? 8 : 12;
    t->intervals.resize(static_cast<size_t>(s.intervalCount) * t->entry);
    constexpr uint32_t kStep = sizeof(chunk) / 12;
    for (uint32_t i = 0; i < s.intervalCount && ok; i += kStep) {
      const uint32_t n = s.intervalCount - i < kStep ? s.intervalCount - i : kStep;
      ok = read(f, s.intervalsAt() + i * 12, chunk, n * 12);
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
      ok = read(f, s.ligaturesAt(), t->ligatures.data(), static_cast<uint32_t>(t->ligatures.size()));
    }
    if (ok) {
      Style probe;
      probe.tables = t.get();
      probe.glyphCount = s.glyphCount;
      for (uint32_t cp = 0; cp < SharedTables::kQuick; ++cp) {
        if (probe.glyphIndex(cp) >= 0) t->quick[cp / 32] |= 1u << (cp % 32);
      }
      for (uint32_t k = 0; k < t->ligatureCount; ++k) {
        t->ligatureLeft |= 1u << ((rd32(t->ligatures.data() + k * 8) >> 16) & 31);
      }
      shared_.push_back(std::move(t));
      found = shared_.back().get();
    }
  }
  if (found != nullptr) {
    ++found->refs;
    s.tables = found;
  }
  s.failed = !ok;
  return &s;
}

// The style with its kerning classes and advances (layout only). At most
// kMaxLoadedStyles have them at a time; the least recently used one goes.
CpFamily::Style* CpFamily::layoutTables(const SizeFile& f, uint8_t style) {
  Style* s = styleTables(f, style);
  if (s == nullptr || s->failed) return nullptr;
  s->lastUse = ++useClock_;
  if (s->layout) return s;
  uint32_t loaded = 0;
  Style* oldest = nullptr;
  for (auto& file : files_) {
    for (auto& other : file->styles) {
      if (!other.layout) continue;
      ++loaded;
      if (oldest == nullptr || other.lastUse < oldest->lastUse) oldest = &other;
    }
  }
  if (loaded >= kMaxLoadedStyles && oldest != nullptr) {
    s->layout = std::move(oldest->layout);  // use its memory
  } else {
    s->layout.reset(new (std::nothrow) LayoutTables);
    if (!s->layout) return nullptr;
  }
  ++stats_.layoutLoads;
  LayoutTables& l = *s->layout;
  memset(l.left, 0, sizeof(l.left));
  memset(l.right, 0, sizeof(l.right));
  for (int16_t& a : l.advances) a = LayoutTables::kNoAdvance;
  // Read each class table in chunks, keep the dense codepoints.
  uint8_t chunk[504];  // 168 entries
  for (int side = 0; side < 2; ++side) {
    const uint32_t at = side == 0 ? s->kernLeftAt() : s->kernRightAt();
    const uint32_t count = side == 0 ? s->kernLeftCount : s->kernRightCount;
    uint8_t* dense = side == 0 ? l.left : l.right;
    bool past = false;  // the table is sorted
    for (uint32_t i = 0; i < count && !past; i += sizeof(chunk) / 3) {
      const uint32_t n = count - i < sizeof(chunk) / 3 ? count - i : static_cast<uint32_t>(sizeof(chunk) / 3);
      if (!read(f, at + i * 3, chunk, n * 3)) break;  // no kerning for the rest
      for (uint32_t k = 0; k < n; ++k) {
        const uint16_t cp = rd16(chunk + k * 3);
        if (cp >= LayoutTables::kLast) {
          past = true;
          break;
        }
        const int32_t d = LayoutTables::denseIndex(cp);
        if (d >= 0) dense[d] = chunk[k * 3 + 2];
      }
    }
  }
  return s;
}

uint32_t CpFamily::glyphKey(const SizeFile& f, uint8_t style, uint32_t cp) const {
  // Never 0: codepoints are below 0x110000.
  return (static_cast<uint32_t>(f.id) << 23 | static_cast<uint32_t>(resolveStyle(f, style)) << 21 | (cp & 0x1FFFFF)) + 1;
}

bool CpFamily::advance16(const SizeFile& f, uint8_t style, uint32_t cp, int16_t* out) {
  // While a page is drawn: the glyph rasterized last, or one in the store.
  const uint32_t key = glyphKey(f, style, cp);
  if (key == lastKey_) {
    *out = lastAdvance_;
    return true;
  }
  if (pageIndex_ != nullptr) {
    if (const uint8_t* g = findPageGlyph(key)) {
      *out = rds16(g + 2);
      return true;
    }
  }
  const int32_t at = LayoutTables::denseIndex(cp);
  if (at >= 0 && !drawOnly_) {
    if (Style* s = layoutTables(f, style)) {
      int16_t& a = s->layout->advances[at];
      if (a == LayoutTables::kNoAdvance) {
        const uint8_t* g = glyphRecord(f, style, cp);
        a = g != nullptr ? static_cast<int16_t>(rd16(g + 2)) : LayoutTables::kMissing;
      }
      if (a == LayoutTables::kMissing) return false;
      *out = a;
      return true;
    }
  }
  const uint8_t* g = glyphRecord(f, style, cp);
  if (g == nullptr) return false;
  *out = static_cast<int16_t>(rd16(g + 2));
  return true;
}

const uint8_t* CpFamily::glyphRecord(const SizeFile& f, uint8_t style, uint32_t cp) {
  const uint8_t id = resolveStyle(f, style);
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(id) << 24 | (cp & 0xFFFFFF);
  if (glyphCache_.empty()) {
    glyphCache_.assign(drawOnly_ ? kDrawGlyphSlots : kGlyphCacheSlots, GlyphSlot{0xFFFFFFFFu, {}, false, false});
  }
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
  if (s == nullptr || s->failed) return nullptr;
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
    b->valid = read(f, s->glyphsAt() + first * 16, b->data, count * 16);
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
  Style* s = layoutTables(f, style);
  if (s == nullptr || s->leftClasses == 0 || s->rightClasses == 0) return 0;
  const uint8_t l = kernClass(f, *s, true, left);
  const uint8_t r = kernClass(f, *s, false, right);
  if (l == 0 || r == 0) return 0;
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24 |
                       static_cast<uint32_t>(l) << 8 | r;
  const uint32_t pair = static_cast<uint32_t>(l) << 8 | r, styleId = resolveStyle(f, style), fileId = f.id & 31u;
  if (kernCache_.empty()) kernCache_.assign(kKernCacheSlots, KernSlot{0, 0, 0, 0, 0});
  bool hit = false;
  KernSlot& slot = way4Of(kernCache_, mix(key), [&](const KernSlot& s) {
    return s.pair == pair && s.style == styleId && s.file == fileId;
  }, &hit);
  if (hit) {
    ++stats_.kernHits;
    return slot.value;
  }
  ++stats_.kernMisses;
  // The whole matrix row: it costs the SD card the same as one byte, and the
  // next pairs often have the same left letter.
  if (!kernRows_) kernRows_.reset(new (std::nothrow) KernRow[kKernRows]);
  int8_t v = 0;
  if (kernRows_ == nullptr) {
    if (!read(f, s->matrixAt() + static_cast<uint32_t>(l - 1) * s->rightClasses + (r - 1), &v, 1)) v = 0;
  } else {
    const uint32_t rowKey = fileId << 16 | styleId << 8 | l;  // l >= 1: never 0
    KernRow* row = nullptr;
    for (uint32_t k = 0; k < kKernRows; ++k) {
      if (kernRows_[k].key == rowKey) row = &kernRows_[k];
    }
    if (row == nullptr) {
      row = &kernRows_[nextKernRow_];
      nextKernRow_ = (nextKernRow_ + 1) % kKernRows;
      row->key = read(f, s->matrixAt() + static_cast<uint32_t>(l - 1) * s->rightClasses, row->values, s->rightClasses)
                     ? rowKey
                     : 0;
    }
    if (row->key != 0) v = row->values[r - 1];
  }
  slot.pair = pair;
  slot.style = styleId;
  slot.file = fileId;
  slot.value = v;
  return v;
}

// The kerning class of a codepoint: the dense table for low codepoints, a
// binary search in the file for the others (3-byte entries, sorted).
uint8_t CpFamily::kernClass(const SizeFile& f, const Style& s, bool left, uint32_t cp) {
  const int32_t dense = LayoutTables::denseIndex(cp);
  if (dense >= 0) return (left ? s.layout->left : s.layout->right)[dense];
  if (cp > 0xFFFF) return 0;
  if (classCache_.empty()) classCache_.assign(kClassCacheSlots, ClassSlot{0xFFFFFFFFu, 0, 0, false});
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
  const uint32_t at = left ? s.kernLeftAt() : s.kernRightAt();
  uint32_t lo = 0, hi = left ? s.kernLeftCount : s.kernRightCount;
  uint8_t e[504];  // 168 entries: the last part of the search in one read
  while (hi - lo > sizeof(e) / 3) {
    const uint32_t mid = (lo + hi) / 2;
    if (!read(f, at + mid * 3, e, 3)) return 0;
    const uint16_t c = rd16(e);
    if (c < cp) lo = mid + 1;
    else hi = mid + 1;
    if (c == cp) lo = mid;
  }
  if (hi > lo && !read(f, at + lo * 3, e, (hi - lo) * 3)) return 0;
  for (uint32_t k = 0; k < hi - lo; ++k) {
    if (rd16(e + k * 3) == cp) return slot.cls = e[k * 3 + 2];
  }
  return 0;
}

const uint8_t* CpFamily::bitmap(const SizeFile& f, uint8_t style, const uint8_t* record) {
  const uint16_t len = rd16(record + 8);
  if (len == 0) return nullptr;
  Style* s = styleTables(f, style);
  if (s == nullptr) return nullptr;
  if (bitmapRing_.empty()) {
    bitmapRing_.assign(kBitmapBytes, 0);
    bitmapIndex_.assign(kBitmapIndexSlots, BitmapSlot{0xFFFFFFFFu, 0, 0});
  }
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
    return read(f, s->bitmapsAt() + dataOffset, bitmapScratch_.data(), len) ? bitmapScratch_.data() : nullptr;
  }
  if (ringHead_ % kBitmapBytes + len > kBitmapBytes) ringHead_ += kBitmapBytes - ringHead_ % kBitmapBytes;
  const uint32_t at = ringHead_ % kBitmapBytes;
  if (!read(f, s->bitmapsAt() + dataOffset, bitmapRing_.data() + at, len)) return nullptr;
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

// The page store holds each glyph of the page: the first 8 bytes of its
// record (width, height, advance, offsets), then the image packed at 2 bits
// per pixel as in the file (4 times smaller than 8-bit coverage), so a page
// of Vietnamese or other scripts fits. A stored glyph needs no font lookup.
const uint8_t* CpFamily::findPageGlyph(uint32_t key) const {
  uint32_t i = mix(key) % kPageSlots;
  for (uint32_t probe = 0; probe < kPageSlots; ++probe, i = (i + 1) % kPageSlots) {
    const PageSlot& ps = pageIndex_[i];
    if (ps.key == key) return pageData_ + ps.offset * 2u;
    if (ps.key == 0) return nullptr;
  }
  return nullptr;
}

// Room for a glyph in the store, with its record; the caller fills in the
// image (*image). False when the store or its index is full.
bool CpFamily::addPageGlyph(uint32_t key, const uint8_t* record, uint8_t** image) {
  const uint32_t bytes = 8 + (static_cast<uint32_t>(record[0]) * record[1] + 3) / 4;
  if (pageUsed_ + bytes > pageDataCap_ || pageKeys_ >= kPageSlots - 1) return false;
  uint32_t i = mix(key) % kPageSlots;
  while (pageIndex_[i].key != 0) i = (i + 1) % kPageSlots;
  pageIndex_[i].key = key;
  pageIndex_[i].offset = static_cast<uint16_t>(pageUsed_ / 2);
  memcpy(pageData_ + pageUsed_, record, 8);
  *image = pageData_ + pageUsed_ + 8;
  pageUsed_ += (bytes + 1) & ~1u;
  ++pageKeys_;
  return true;
}

const uint8_t* CpFamily::pageGlyph(const SizeFile& f, uint8_t style, uint32_t cp) {
  if (pageIndex_ == nullptr) return nullptr;
  const uint32_t key = glyphKey(f, style, cp);
  if (const uint8_t* g = findPageGlyph(key)) {
    ++stats_.bitmapHits;
    return g;
  }
  const uint8_t* g = glyphRecord(f, style, cp);
  if (g == nullptr) return nullptr;
  uint8_t record[16];
  memcpy(record, g, 16);  // the cache slot may move on the bitmap read
  const uint32_t size = static_cast<uint32_t>(record[0]) * record[1];
  const uint8_t* packed = size > 0 ? bitmap(f, style, record) : nullptr;
  if (size > 0 && packed == nullptr) return nullptr;
  uint8_t* image = nullptr;
  if (!addPageGlyph(key, record, &image)) return nullptr;
  if (size > 0) memcpy(image, packed, (size + 3) / 4);
  return image - 8;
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
  pageCap_ = cap - indexBytes < 0x1FFFE ? cap - indexBytes : 0x1FFFE;  // 16-bit offsets, in 2-byte steps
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

void CpFamily::prewarmPage(const freeink::book::Page& page) {
  if (pageIndex_ == nullptr) return;
  // Images to read: each has its place in the store already.
  struct Want {
    uint32_t at;      // absolute file offset
    uint32_t dest;    // in the page store
    uint16_t len;     // packed bytes
    uint8_t file;
  };
  size_t maxWants = 512;
  Want* wants = nullptr;
  size_t dataCap = pageCap_;
  if (wants_ != nullptr) {  // a separate list: the kept glyphs stay intact
    maxWants = wantsBytes_ / sizeof(Want);
    wants = reinterpret_cast<Want*>(wants_);
  } else {  // at the end of the store, the images at its start
    if (pageCap_ < maxWants * sizeof(Want) + 4096) return;
    const size_t at = (pageCap_ - maxWants * sizeof(Want)) & ~static_cast<size_t>(7);
    wants = reinterpret_cast<Want*>(pageData_ + at);
    dataCap = at;
  }
  pageDataCap_ = dataCap;  // while the requests sit at the end of the store
  size_t n = 0;
  for (uint16_t r = 0; r < page.runCount && n < maxWants; ++r) {
    const freeink::book::PageTextRun& run = page.runs[r];
    const SizeFile* f = pick(run.sizePx);
    if (f == nullptr) continue;
    const uint8_t style = resolveStyle(*f, run.styleFlags & 3);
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
      const uint32_t key = glyphKey(*f, style, cp);
      if (findPageGlyph(key) != nullptr) continue;  // on this page already, or kept from an earlier one
      const uint8_t* g = glyphRecord(*f, style, cp);
      if (g == nullptr) continue;
      const uint16_t len = rd16(g + 8);
      const uint32_t dataOffset = rd32(g + 12);
      const uint32_t size = static_cast<uint32_t>(g[0]) * g[1];
      if (size > 0 && (len == 0 || (size + 3) / 4 != len)) continue;
      uint8_t* image = nullptr;
      if (!addPageGlyph(key, g, &image)) continue;
      if (size == 0) continue;
      wants[n++] = {f->styles[style].bitmapsAt() + dataOffset, static_cast<uint32_t>(image - pageData_), len, f->id};
    }
  }
  std::sort(wants, wants + n, [](const Want& a, const Want& b) {
    return a.file != b.file ? a.file < b.file : a.at < b.at;
  });
  // Join images less than 256 bytes apart, up to 2 KB, into one read.
  uint8_t chunk[2048];
  size_t i = 0;
  while (i < n) {
    size_t j = i + 1;
    while (j < n && wants[j].file == wants[i].file && wants[j].at >= wants[j - 1].at &&
           wants[j].at < wants[j - 1].at + wants[j - 1].len + 256 &&
           wants[j].at + wants[j].len - wants[i].at <= sizeof(chunk)) {
      ++j;
    }
    const uint32_t start = wants[i].at;
    const uint32_t len = wants[j - 1].at + wants[j - 1].len - start;
    const SizeFile* f = nullptr;
    for (const auto& file : files_) {
      if (file->id == wants[i].file) f = file.get();
    }
    // A single image larger than the chunk goes straight to its place.
    uint8_t* to = len <= sizeof(chunk) ? chunk : pageData_ + wants[i].dest;
    const bool ok = f != nullptr && read(*f, start, to, len);
    if (!ok) keptBuf_ = nullptr;  // blank on this page; read again for the next one
    for (size_t w = i; w < j; ++w) {
      if (!ok) memset(pageData_ + wants[w].dest, 0, wants[w].len);
      else if (to == chunk) memcpy(pageData_ + wants[w].dest, chunk + (wants[w].at - start), wants[w].len);
    }
    i = j;
  }
  pageDataCap_ = pageCap_;  // the request list is no longer needed
}

void CpFamily::endPageGlyphs() {
  keptUsed_ = pageUsed_;
  keptKeys_ = pageKeys_;
  wants_ = nullptr;
  lastKey_ = 0;
  pageIndex_ = nullptr;
  pageData_ = nullptr;
  pageCap_ = 0;
  pageUsed_ = 0;
}

uint32_t CpFamily::ligature(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right) {
  if (left > 0xFFFF || right > 0xFFFF) return 0;
  Style* s = styleTables(f, style);
  if (s == nullptr || s->tables == nullptr || (s->tables->ligatureLeft >> (left & 31) & 1) == 0) return 0;
  const uint32_t key = left << 16 | right;
  for (uint8_t i = 0; i < s->ligatureCount; ++i) {
    if (rd32(s->tables->ligatures.data() + i * 8) == key) return rd32(s->tables->ligatures.data() + i * 8 + 4);
  }
  return 0;
}

class CpFamily::Face : public freeink::font::RasterFont {
 public:
  Face(CpFamily* family, uint8_t style) : family_(family), style_(style) {}

  // The character table answers this; no glyph record is read.
  bool hasGlyph(uint32_t codepoint) const override {
    const SharedTables* t = family_->faceTables(style_);
    if (t == nullptr) return false;
    if (codepoint < SharedTables::kQuick) return (t->quick[codepoint / 32] >> (codepoint % 32) & 1) != 0;
    const SizeFile* f = family_->pick(28);
    return f->styles[family_->resolveStyle(*f, style_)].glyphIndex(codepoint) >= 0;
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
    const SharedTables* t = family_->faceTables(style_);
    if (t == nullptr || (t->ligatureLeft >> (left & 31) & 1) == 0) return 0;
    return family_->ligature(*family_->pick(28), style_, left, right);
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
    // From the page store when the glyph is there (or fits): the record and
    // the packed image. Else from the caches.
    uint8_t copy[16];
    const uint8_t* record = family_->pageGlyph(*f, style_, codepoint);
    const uint8_t* stored = record != nullptr ? record + 8 : nullptr;
    const uint8_t* packed = stored;
    if (record == nullptr) {
      const uint8_t* g = family_->glyphRecord(*f, style_, codepoint);
      if (g == nullptr) return nullptr;
      memcpy(copy, g, 16);  // the cache slot may move on the bitmap read
      record = copy;
      if (record[0] && record[1]) packed = family_->bitmap(*f, style_, record);
    }
    const uint16_t w = record[0], h = record[1];
    if (family_->packedMode_ && stored != nullptr) {
      bitmap_.pixels = stored;  // the caller draws the packed image (packedFor)
    } else {
      std::vector<uint8_t>& pixels = family_->pixels_;
      pixels.assign(static_cast<size_t>(w) * h, 0);
      if (packed != nullptr) unpack2bit(packed, static_cast<uint32_t>(w) * h, pixels.data());
      bitmap_.pixels = pixels.data();
    }
    family_->lastPixels_ = bitmap_.pixels;
    family_->lastPacked_ = stored;
    family_->lastKey_ = family_->glyphKey(*f, style_, codepoint);
    family_->lastAdvance_ = rds16(record + 2);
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
  bool startsLigature(uint32_t codepoint) override {
    for (uint8_t s = 0; s < 4; ++s) {
      const SharedTables* t = family_->faceTables(s);
      if (t == nullptr || (t->ligatureLeft >> (codepoint & 31) & 1) != 0) return true;
    }
    return false;
  }

 private:
  CpFamily* family_;
};

CpFamily::CpFamily() = default;  // each cache is made on its first use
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
    if (rd32(t + 4) > 0xFFFF) return false;
    st.intervalCount = static_cast<uint16_t>(rd32(t + 4));
    st.glyphCount = rd32(t + 8);
    st.advanceY = t[12];
    st.ascender = rds16(t + 13);
    st.descender = rds16(t + 15);
    st.kernLeftCount = rd16(t + 17);
    st.kernRightCount = rd16(t + 19);
    st.leftClasses = t[21];
    st.rightClasses = t[22];
    st.ligatureCount = t[23];
    st.base = rd32(t + 24);
  }
  if (!f->styles[0].present()) return false;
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
  for (Picked& p : picked_) p = {};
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
  // Asked for every character, with two sizes in turn (the text's and 28).
  for (const Picked& p : picked_) {
    if (p.sizePx == sizePx && p.file != nullptr) return p.file;
  }
  const SizeFile* best = nullptr;
  for (const auto& f : files_) {
    if (best == nullptr || std::abs(f->px - sizePx) < std::abs(best->px - sizePx)) best = f.get();
  }
  picked_[nextPicked_] = {sizePx, best};
  nextPicked_ = static_cast<uint8_t>((nextPicked_ + 1) % 4);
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
             bitmapIndex_.size() * sizeof(BitmapSlot) + bitmapScratch_.capacity() + pixels_.capacity();
  for (const auto& f : files_) {
    n += sizeof(SizeFile);
    for (const auto& s : f->styles) n += s.layout ? sizeof(LayoutTables) : 0;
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
