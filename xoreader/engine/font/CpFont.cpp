#include "CpFont.h"

#include <OtShaper.h>
#include <text/Bidi.h>
#include <text/Indic.h>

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

// A slot of a 4-way set-associative cache with "not recently used"
// replacement: a hit marks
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
  // A table for Latin letters (below U+0250), dashes and quotes
  // (U+2010-U+2027) and Vietnamese letters (U+1EA0-U+1EFF); others are looked
  // up in the file (a binary search, about 4 reads). It has pages of 64
  // codepoints, and a page exists when a text uses one of its letters: a
  // technical book has 12 sizes and styles, some of them only for figures.
  static constexpr uint32_t kPage = 64;
  static constexpr uint32_t kPages = 12;
  static constexpr uint32_t kLatin = 0x250;    // pages 0-9
  static constexpr uint32_t kPunct0 = 0x2010;  // in page 9, from 600
  static constexpr uint32_t kPunctN = 0x18;
  static constexpr uint32_t kPunctAt = 600;
  static constexpr uint32_t kViet0 = 0x1EA0;   // pages 10 and 11
  static constexpr uint32_t kVietN = 0x60;
  static constexpr uint32_t kVietAt = 640;
  static constexpr uint32_t kLast = kPunct0 + kPunctN;  // no codepoint of the table from here on
  static int32_t denseIndex(uint32_t cp) {
    if (cp < kLatin) return static_cast<int32_t>(cp);
    if (cp - kViet0 < kVietN) return static_cast<int32_t>(kVietAt + cp - kViet0);
    if (cp - kPunct0 < kPunctN) return static_cast<int32_t>(kPunctAt + cp - kPunct0);
    return -1;
  }
  // Advances (1/16 px) of the dense codepoints, filled on first use, so
  // layout needs no glyph record for Latin and Vietnamese text.
  // kNoAdvance: not looked up yet; kMissing: no glyph.
  static constexpr int16_t kNoAdvance = INT16_MIN;
  static constexpr int16_t kMissing = INT16_MIN + 1;
  std::unique_ptr<int16_t[]> pages[kPages];
  int16_t* advance(uint32_t dense) {
    std::unique_ptr<int16_t[]>& page = pages[dense / kPage];
    if (!page) {
      page.reset(new (std::nothrow) int16_t[kPage]);
      if (!page) return nullptr;  // short of memory: the glyph's record tells
      for (uint32_t k = 0; k < kPage; ++k) page[k] = kNoAdvance;
    }
    return &page[dense % kPage];
  }
  ClassTables* classes;  // shared with the other sizes of the style
};

// The kerning classes. All sizes of a style have the same ones, so a layout
// with many sizes holds them once, in the same pages.
struct CpFamily::ClassTables {
  uint32_t hash;  // of the tables in the file
  uint16_t refs;
  bool written;   // saveLayoutCaches
  // The first codepoint of each kClassStep entries of the class tables in
  // the file: a class that is not dense takes one read.
  static constexpr uint32_t kClassStep = 168;  // 504 bytes
  static constexpr uint32_t kClassSteps = 16;  // a longer table: a binary search in the file
  uint16_t firstOf[2][kClassSteps];
  // The widest gap between two entries: no class there, so no read (the CJK
  // characters are in it).
  uint16_t gapFrom[2];
  uint16_t gapTo[2];
  struct Page {
    uint8_t classes[2][LayoutTables::kPage];  // left, right
  };
  std::unique_ptr<Page> pages[LayoutTables::kPages];  // the last member: saveLayoutCaches writes the others
};

// One style of one size file. The header fields are always present (12
// files x 4 styles on the X4, so they are few); the tables are loaded the
// first time layout or drawing uses the style.
struct CpFamily::Style {
  uint32_t base = 0;  // file offset of the style's data (0: the file has no such style)
  uint32_t glyphCount = 0;
  uint32_t shapingAt = 0;  // file offset of the shaping data; 0: none
  uint32_t lastUse = 0;
  uint32_t tablesHash = 0;  // of the character and ligature tables, once read
  SharedTables* tables = nullptr;          // shared with the sizes that have the same tables
  std::unique_ptr<LayoutTables> layout;    // advances, and the kerning classes
  uint32_t classHash = 0;                  // of the kerning classes, once read
  bool classHashed = false;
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
  mutable int16_t capHeight[4] = {};  // of a style, when it was asked for
  Style styles[4];
  mutable bool open = true;      // the file handle is open (addFile opened it)
  mutable uint32_t lastRead = 0;
};

// At most this many font files keep an open handle (about 0.6 KB each on
// the X4); a book reads 3-4 sizes, the family has 12.
constexpr uint32_t kMaxOpenFontFiles = 4;

bool CpFamily::read(const SizeFile& f, uint32_t offset, void* dst, uint32_t len, Stats::Kind kind) {
  ++stats_.reads;
  ++stats_.byKind[kind];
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
      dropLayout(s);
    }
  }
}

void CpFamily::beginLayout() {
  drawOnly_ = false;
  tablesMissing_ = false;
  std::vector<GlyphSlot>().swap(glyphCache_);  // the next lookup makes the full cache
}

void CpFamily::endLayout() {
  drawOnly_ = true;
  shaping_.reset();
  releaseWords();
  for (auto& f : files_) {
    for (auto& s : f->styles) dropLayout(s);
  }
  std::vector<GlyphSlot>().swap(glyphCache_);
  std::vector<KernSlot>().swap(kernCache_);
  kernRows_.reset();
  std::vector<ClassSlot>().swap(classCache_);
  std::vector<uint8_t>().swap(bitmapRing_);
  std::vector<BitmapSlot>().swap(bitmapIndex_);
  std::vector<uint8_t>().swap(bitmapScratch_);
}

namespace {
// Host tests: XO_FONT_TABLES=N acts as a device with memory for N tables.
uint32_t tablesThatFit() {
#if !defined(ARDUINO)
  if (const char* n = getenv("XO_FONT_TABLES")) return static_cast<uint32_t>(atoi(n));
#endif
  return UINT32_MAX;
}

constexpr uint32_t kCachesVersion = 3;

struct CachesHeader {
  char magic[4];
  uint32_t version;
  uint32_t fonts;    // the family's fingerprint
  uint32_t sizes[4]; // of the parts, in bytes: a build with other sizes does not use the file
  uint32_t count;    // layout tables, or glyphs
};

struct TablesHeader {
  uint32_t file, style;
  uint32_t classHash;
  // The pages that follow, one bit for each: first those of the advances,
  // then the classes with theirs. Without kHasClasses, an earlier style of
  // the file has the classes.
  uint16_t advancePages, classPages;
};
constexpr uint16_t kHasClasses = 0x8000;
constexpr uint32_t kTablesFormat = 5;
}  // namespace

bool CpFamily::saveLayoutCaches(const WriteFn& write) {
  if (glyphCache_.empty() || kernCache_.empty() || classCache_.empty() || drawOnly_) return false;
  CachesHeader h{{'X', 'O', 'F', 'C'}, kCachesVersion, fingerprint_, {}, 0};
  h.sizes[0] = static_cast<uint32_t>(glyphCache_.size() * sizeof(GlyphSlot));
  h.sizes[1] = static_cast<uint32_t>(kernCache_.size() * sizeof(KernSlot));
  h.sizes[2] = static_cast<uint32_t>(classCache_.size() * sizeof(ClassSlot));
  h.sizes[3] = kTablesFormat;
  for (const auto& f : files_) {
    for (const Style& s : f->styles) h.count += s.layout ? 1 : 0;
  }
  bool ok = write(&h, sizeof(h)) && write(glyphCache_.data(), h.sizes[0]) && write(kernCache_.data(), h.sizes[1]) &&
            write(classCache_.data(), h.sizes[2]);
  for (const auto& f : files_) {
    for (uint32_t k = 0; k < 4; ++k) {
      if (!ok || !f->styles[k].layout) continue;
      const LayoutTables& l = *f->styles[k].layout;
      ClassTables& c = *l.classes;
      TablesHeader t{f->id, k, c.hash, 0, 0};
      for (uint32_t p = 0; p < LayoutTables::kPages; ++p) {
        if (l.pages[p]) t.advancePages = static_cast<uint16_t>(t.advancePages | 1u << p);
        if (!c.written && c.pages[p]) t.classPages = static_cast<uint16_t>(t.classPages | 1u << p);
      }
      if (!c.written) t.classPages |= kHasClasses;
      ok = write(&t, sizeof(t));
      for (uint32_t p = 0; p < LayoutTables::kPages && ok; ++p) {
        if (l.pages[p]) ok = write(l.pages[p].get(), LayoutTables::kPage * sizeof(int16_t));
      }
      if (ok && !c.written) ok = write(&c, offsetof(ClassTables, pages));
      for (uint32_t p = 0; p < LayoutTables::kPages && ok && !c.written; ++p) {
        if (c.pages[p]) ok = write(c.pages[p].get(), sizeof(ClassTables::Page));
      }
      c.written = true;
    }
  }
  for (ClassTables* c : classTables_) c->written = false;
  if (ok) layoutReadsKept_ = layoutReads();
  return ok;
}

bool CpFamily::loadLayoutCaches(const ReadFn& read) {
  layoutReadsKept_ = layoutReads();
  CachesHeader h;
  if (!read(0, &h, sizeof(h)) || memcmp(h.magic, "XOFC", 4) != 0 || h.version != kCachesVersion ||
      h.fonts != fingerprint_ || h.sizes[0] != kGlyphCacheSlots * sizeof(GlyphSlot) ||
      h.sizes[1] != kKernCacheSlots * sizeof(KernSlot) || h.sizes[2] != kClassCacheSlots * sizeof(ClassSlot) ||
      h.sizes[3] != kTablesFormat || h.count > kMaxLoadedStyles) {
    return false;
  }
  glyphCache_.resize(kGlyphCacheSlots);
  kernCache_.resize(kKernCacheSlots);
  classCache_.resize(kClassCacheSlots);
  uint32_t at = sizeof(h);
  bool ok = read(at, glyphCache_.data(), h.sizes[0]) && read(at + h.sizes[0], kernCache_.data(), h.sizes[1]) &&
            read(at + h.sizes[0] + h.sizes[1], classCache_.data(), h.sizes[2]);
  at += h.sizes[0] + h.sizes[1] + h.sizes[2];
  for (uint32_t k = 0; k < h.count && ok; ++k) {
    TablesHeader t;
    ok = read(at, &t, sizeof(t)) && t.file < files_.size() && t.style < 4;
    if (!ok) break;
    if (k >= tablesThatFit() || !roomForTables(k)) break;  // short of memory: this style loads when it is needed
    std::unique_ptr<LayoutTables> tables(new (std::nothrow) LayoutTables);
    if (!tables) break;
    at += sizeof(t);
    const auto next = [&](void* to, uint32_t bytes) {
      ok = ok && to != nullptr && read(at, to, bytes);
      at += bytes;
    };
    for (uint32_t p = 0; p < LayoutTables::kPages; ++p) {
      if ((t.advancePages >> p & 1) == 0) continue;
      tables->pages[p].reset(new (std::nothrow) int16_t[LayoutTables::kPage]);
      next(tables->pages[p].get(), LayoutTables::kPage * sizeof(int16_t));
    }
    ClassTables* classes = nullptr;
    if ((t.classPages & kHasClasses) != 0) {
      classes = new (std::nothrow) ClassTables();
      if (classes == nullptr) break;
      next(classes, offsetof(ClassTables, pages));
      classes->refs = 0;
      classes->written = false;
      classTables_.push_back(classes);  // freeUnusedClasses, when something fails
      ok = ok && classes->hash == t.classHash;
      for (uint32_t p = 0; p < LayoutTables::kPages; ++p) {
        if ((t.classPages >> p & 1) == 0) continue;
        classes->pages[p].reset(new (std::nothrow) ClassTables::Page);
        next(classes->pages[p].get(), sizeof(ClassTables::Page));
      }
    } else {
      for (ClassTables* c : classTables_) classes = c->hash == t.classHash ? c : classes;
      ok = ok && classes != nullptr;
    }
    if (!ok) break;
    ++classes->refs;
    tables->classes = classes;
    Style& s = files_[t.file]->styles[t.style];
    dropLayout(s);
    s.layout = std::move(tables);
    s.classHash = t.classHash;
    s.classHashed = true;
  }
  if (!ok) {  // a damaged file: start with empty caches
    std::vector<GlyphSlot>().swap(glyphCache_);
    std::vector<KernSlot>().swap(kernCache_);
    std::vector<ClassSlot>().swap(classCache_);
    for (auto& f : files_) {
      for (auto& s : f->styles) dropLayout(s);
    }
  }
  freeUnusedClasses();
  return ok;
}

bool CpFamily::savePageGlyphs(const WriteFn& write) {
  if (keptBuf_ == nullptr || pageIndex_ != nullptr) return false;
  const uint32_t indexBytes = kPageSlots * sizeof(PageSlot);
  const CachesHeader h{{'X', 'O', 'P', 'G'}, kCachesVersion, fingerprint_,
                       {indexBytes, static_cast<uint32_t>(keptCap_), static_cast<uint32_t>(keptUsed_), pageStamp_}, keptKeys_};
  if (!write(&h, sizeof(h)) || !write(keptBuf_, indexBytes + static_cast<uint32_t>(keptUsed_))) return false;
  newPageGlyphs_ = 0;
  return true;
}

bool CpFamily::loadPageGlyphs(uint8_t* buf, size_t cap, const ReadFn& read) {
  const uint32_t indexBytes = kPageSlots * sizeof(PageSlot);
  CachesHeader h;
  if (!read(0, &h, sizeof(h)) || memcmp(h.magic, "XOPG", 4) != 0 || h.version != kCachesVersion ||
      h.fonts != fingerprint_ || h.sizes[0] != indexBytes || h.sizes[1] != cap || cap < indexBytes ||
      h.sizes[2] > cap - indexBytes || h.count >= kPageSlots || !read(sizeof(h), buf, indexBytes + h.sizes[2])) {
    return false;
  }
  keptBuf_ = buf;
  keptCap_ = cap;
  keptUsed_ = h.sizes[2];
  keptKeys_ = h.count;
  pageStamp_ = static_cast<uint8_t>(h.sizes[3]);
  newPageGlyphs_ = 0;
  return true;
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

void CpFamily::dropLayout(Style& s) {
  if (!s.layout) return;
  --s.layout->classes->refs;
  s.layout.reset();
  freeUnusedClasses();
}

void CpFamily::freeUnusedClasses() {
  for (size_t k = classTables_.size(); k-- > 0;) {
    if (classTables_[k]->refs > 0) continue;
    delete classTables_[k];
    classTables_.erase(classTables_.begin() + static_cast<std::ptrdiff_t>(k));
  }
}

// The first tables always; more of them only while enough memory is left.
bool CpFamily::roomForTables(uint32_t loaded) const {
  return loaded < kAlwaysLoadedStyles || (loaded < kMaxLoadedStyles && (memoryLeft_ == nullptr || memoryLeft_() > kMemoryForTables));
}

// Reads the class tables of a style in chunks. With `hash`: all of them, for
// the pages that `c` has, and firstOf and the gaps. Else only what belongs
// to `page`.
bool CpFamily::readClasses(const SizeFile& f, const Style& s, ClassTables* c, uint32_t* hash, uint32_t page) {
  const auto add = [hash](const uint8_t* bytes, uint32_t n) {
    for (uint32_t k = 0; k < n; ++k) *hash = (*hash ^ bytes[k]) * 16777619u;
  };
  uint8_t chunk[504];  // 168 entries
  static_assert(sizeof(chunk) == ClassTables::kClassStep * 3, "one step per read");
  for (int side = 0; side < 2; ++side) {
    const uint32_t at = side == 0 ? s.kernLeftAt() : s.kernRightAt();
    const uint32_t count = side == 0 ? s.kernLeftCount : s.kernRightCount;
    if (hash != nullptr) {
      add(reinterpret_cast<const uint8_t*>(&count), sizeof(count));
      for (uint16_t& first : c->firstOf[side]) first = 0xFFFF;
    }
    uint16_t before = 0;
    for (uint32_t i = 0; i < count; i += ClassTables::kClassStep) {
      const uint32_t n = std::min(count - i, ClassTables::kClassStep), step = i / ClassTables::kClassStep;
      if (hash == nullptr && step < ClassTables::kClassSteps) {
        // Has this step a codepoint of the page?
        const uint32_t from = c->firstOf[side][step];
        const uint32_t to = step + 1 < ClassTables::kClassSteps && i + n < count ? c->firstOf[side][step + 1] : 0x10000u;
        const auto meets = [&](uint32_t lo, uint32_t hi) { return from < hi && lo < to; };
        const uint32_t lo = page < 10 ? page * LayoutTables::kPage : LayoutTables::kViet0 + (page - 10) * LayoutTables::kPage;
        if (!meets(lo, lo + LayoutTables::kPage) &&
            !(page == LayoutTables::kPunctAt / LayoutTables::kPage && meets(LayoutTables::kPunct0, LayoutTables::kLast))) {
          continue;
        }
      }
      if (!read(f, at + i * 3, chunk, n * 3)) return false;  // no kerning for the rest
      if (hash != nullptr) add(chunk, n * 3);
      if (hash != nullptr && step < ClassTables::kClassSteps) c->firstOf[side][step] = rd16(chunk);
      for (uint32_t k = 0; k < n; ++k) {
        const uint16_t cp = rd16(chunk + k * 3);  // the table is sorted
        if (hash != nullptr && cp - before > c->gapTo[side] - c->gapFrom[side]) {
          c->gapFrom[side] = before;
          c->gapTo[side] = cp;
        }
        before = cp;
        if (cp >= LayoutTables::kLast) continue;
        const int32_t d = LayoutTables::denseIndex(cp);
        if (d < 0) continue;
        const uint32_t p = static_cast<uint32_t>(d) / LayoutTables::kPage;
        if ((hash != nullptr || p == page) && c->pages[p]) c->pages[p]->classes[side][d % LayoutTables::kPage] = chunk[k * 3 + 2];
      }
    }
  }
  return true;
}

// The kerning classes of a style: those of another size when they are equal
// (the hash tells; it is read once per style), else from the file.
CpFamily::ClassTables* CpFamily::classesOf(const SizeFile& f, Style& s) {
  const auto equal = [&]() -> ClassTables* {
    for (ClassTables* c : classTables_) {
      if (c->hash == s.classHash) return c;
    }
    return nullptr;
  };
  if (s.classHashed) {
    if (ClassTables* c = equal()) return c;
  }
  auto* c = new (std::nothrow) ClassTables();
  if (c == nullptr) return nullptr;
  for (uint32_t p = 0; p < LayoutTables::kPages; ++p) {
    if ((classPagesUsed_ >> p & 1) != 0) c->pages[p].reset(new (std::nothrow) ClassTables::Page());
  }
  uint32_t hash = 2166136261u;
  const bool ok = readClasses(f, s, c, &hash, LayoutTables::kPages);
  s.classHash = hash;
  s.classHashed = ok;
  if (ClassTables* other = ok ? equal() : nullptr) {
    delete c;
    return other;
  }
  c->hash = hash;
  classTables_.push_back(c);
  return c;
}

// The style with its kerning classes and advances (layout only). At most
// kMaxLoadedStyles have them at a time; the least recently used one goes.
CpFamily::Style* CpFamily::layoutTables(const SizeFile& f, uint8_t style) {
  Style* s = styleTables(f, style);
  if (s == nullptr || s->failed) return nullptr;
  s->lastUse = ++useClock_;
  if (s->layout) return s;
  uint32_t loaded = 0;
  const auto oldest = [&]() -> Style* {
    Style* found = nullptr;
    loaded = 0;
    for (auto& file : files_) {
      for (auto& other : file->styles) {
        if (!other.layout) continue;
        ++loaded;
        if (found == nullptr || other.lastUse < found->lastUse) found = &other;
      }
    }
    return found;
  };
  Style* last = oldest();
  if (!roomForTables(loaded) && last != nullptr) dropLayout(*last);
  // Short of memory: another style goes, which is slower, but correct.
  ClassTables* classes = nullptr;
  for (;;) {
    last = oldest();
    if (loaded < tablesThatFit()) {
      s->layout.reset(new (std::nothrow) LayoutTables);
      if (s->layout) {
        classes = classesOf(f, *s);
        if (classes != nullptr) break;
        s->layout.reset();
      }
    }
    if (last == nullptr) {
      tablesMissing_ = true;
      return nullptr;
    }
    dropLayout(*last);
  }
  ++classes->refs;
  s->layout->classes = classes;
  ++stats_.layoutLoads;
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
      if (int16_t* a = s->layout->advance(static_cast<uint32_t>(at))) {
        if (*a == LayoutTables::kNoAdvance) {
          const uint8_t* g = glyphRecord(f, style, cp);
          *a = g != nullptr ? static_cast<int16_t>(rd16(g + 2)) : LayoutTables::kMissing;
        }
        if (*a == LayoutTables::kMissing) return false;
        *out = *a;
        return true;
      }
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
    b->valid = read(f, s->glyphsAt() + first * 16, b->data, count * 16, Stats::kRecords);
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
  if (left > 0xFFFF || right > 0xFFFF) return 0;  // the classes have 16 bits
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
    if (!read(f, s->matrixAt() + static_cast<uint32_t>(l - 1) * s->rightClasses + (r - 1), &v, 1, Stats::kKerning)) v = 0;
  } else {
    const uint32_t rowKey = fileId << 16 | styleId << 8 | l;  // l >= 1: never 0
    KernRow* row = nullptr;
    for (uint32_t k = 0; k < kKernRows; ++k) {
      if (kernRows_[k].key == rowKey) row = &kernRows_[k];
    }
    if (row == nullptr) {
      row = &kernRows_[nextKernRow_];
      nextKernRow_ = (nextKernRow_ + 1) % kKernRows;
      row->key = read(f, s->matrixAt() + static_cast<uint32_t>(l - 1) * s->rightClasses, row->values, s->rightClasses, Stats::kKerning)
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
  if (dense >= 0) {
    ClassTables& c = *s.layout->classes;
    const uint32_t page = static_cast<uint32_t>(dense) / LayoutTables::kPage;
    if (!c.pages[page]) {
      classPagesUsed_ = static_cast<uint16_t>(classPagesUsed_ | 1u << page);  // the next style gets it with its first pass
      c.pages[page].reset(new (std::nothrow) ClassTables::Page());
      if (c.pages[page] && !readClasses(f, s, &c, nullptr, page)) c.pages[page].reset();
    }
    if (c.pages[page]) return c.pages[page]->classes[left ? 0 : 1][dense % LayoutTables::kPage];
    // Short of memory: as for the other codepoints.
  }
  if (cp > 0xFFFF) return 0;
  if (cp > s.layout->classes->gapFrom[left ? 0 : 1] && cp < s.layout->classes->gapTo[left ? 0 : 1]) return 0;
  if (classCache_.empty()) classCache_.assign(kClassCacheSlots, ClassSlot{0, 0, 0, 0, 0, 0});
  const uint32_t file = f.id, style = static_cast<uint32_t>(&s - f.styles), side = left ? 1 : 0;
  const uint32_t key = file << 26 | style << 24 | side << 23 | cp;
  bool hit = false;
  // The slot has 4 bits for the file; a family with more than 16 sizes would
  // need the full id, so those files do not use the cache.
  ClassSlot none{};
  ClassSlot& slot = file > 15 ? none : way4Of(classCache_, mix(key * 0x9E3779B1u), [&](const ClassSlot& c) {
    return c.cp == cp && c.file == file && c.style == style && c.left == side;
  }, &hit);
  if (hit) return static_cast<uint8_t>(slot.cls);
  slot.cp = cp;
  slot.file = file & 15u;
  slot.style = style;
  slot.left = side;
  slot.cls = 0;
  const uint32_t at = left ? s.kernLeftAt() : s.kernRightAt();
  uint32_t lo = 0, hi = left ? s.kernLeftCount : s.kernRightCount;
  uint8_t e[504];  // 168 entries: the last part of the search in one read
  if (hi <= ClassTables::kClassStep * ClassTables::kClassSteps) {
    const uint16_t* firstOf = s.layout->classes->firstOf[left ? 0 : 1];
    const uint32_t steps = (hi + ClassTables::kClassStep - 1) / ClassTables::kClassStep;
    uint32_t step = 0;
    while (step + 1 < steps && firstOf[step + 1] <= cp) ++step;
    if (steps == 0 || cp < firstOf[step]) return 0;
    lo = step * ClassTables::kClassStep;
    hi = std::min(hi, lo + ClassTables::kClassStep);
  }
  while (hi - lo > sizeof(e) / 3) {
    const uint32_t mid = (lo + hi) / 2;
    if (!read(f, at + mid * 3, e, 3, Stats::kClasses)) return 0;
    const uint16_t c = rd16(e);
    if (c < cp) lo = mid + 1;
    else hi = mid + 1;
    if (c == cp) lo = mid;
  }
  if (hi > lo && !read(f, at + lo * 3, e, (hi - lo) * 3, Stats::kClasses)) return 0;
  for (uint32_t k = 0; k < hi - lo; ++k) {
    if (rd16(e + k * 3) == cp) {
      slot.cls = e[k * 3 + 2];
      return e[k * 3 + 2];
    }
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
    return read(f, s->bitmapsAt() + dataOffset, bitmapScratch_.data(), len, Stats::kBitmaps) ? bitmapScratch_.data() : nullptr;
  }
  if (ringHead_ % kBitmapBytes + len > kBitmapBytes) ringHead_ += kBitmapBytes - ringHead_ % kBitmapBytes;
  const uint32_t at = ringHead_ % kBitmapBytes;
  if (!read(f, s->bitmapsAt() + dataOffset, bitmapRing_.data() + at, len, Stats::kBitmaps)) return nullptr;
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
CpFamily::PageSlot* CpFamily::findPageSlot(uint32_t key) const {
  uint32_t i = mix(key) % kPageSlots;
  for (uint32_t probe = 0; probe < kPageSlots; ++probe, i = (i + 1) % kPageSlots) {
    PageSlot& ps = pageIndex_[i];
    if (ps.key == key) return &ps;
    if (ps.key == 0) return nullptr;
  }
  return nullptr;
}

const uint8_t* CpFamily::findPageGlyph(uint32_t key) const {
  const PageSlot* ps = findPageSlot(key);
  return ps != nullptr ? pageData_ + ps->offset * 2u : nullptr;
}

namespace {
// The bytes of a glyph in the page store: 8 of its record, then the image.
uint32_t storedBytes(const uint8_t* glyph) {
  return (8 + (static_cast<uint32_t>(glyph[0]) * glyph[1] + 3) / 4 + 1) & ~1u;
}
}  // namespace

bool CpFamily::compactPageGlyphs() {
  // The list of glyphs in the order of the data: in the caller's scratch.
  if (wants_ == nullptr || wantsBytes_ < pageKeys_ * sizeof(PageSlot)) return false;
  auto* list = reinterpret_cast<PageSlot*>(wants_);
  uint32_t n = 0;
  uint32_t bytesOf[256] = {};  // by number of uses
  for (uint32_t i = 0; i < kPageSlots; ++i) {
    if (pageIndex_[i].key == 0) continue;
    list[n++] = pageIndex_[i];
    bytesOf[pageIndex_[i].uses] += storedBytes(pageData_ + pageIndex_[i].offset * 2u);
  }
  // Keep every glyph with more than `least` uses, then some with `least`.
  uint32_t room = static_cast<uint32_t>(pageCap_ / 2);
  int least = 255;
  while (least > 0 && bytesOf[least] <= room) room -= bytesOf[least--];
  std::sort(list, list + n, [](const PageSlot& a, const PageSlot& b) { return a.offset < b.offset; });
  memset(pageIndex_, 0, kPageSlots * sizeof(PageSlot));
  uint32_t to = 0, kept = 0;
  for (uint32_t k = 0; k < n; ++k) {
    const uint8_t* from = pageData_ + list[k].offset * 2u;
    const uint32_t bytes = storedBytes(from);
    if (list[k].uses < least) continue;
    if (list[k].uses == least) {
      if (bytes > room || kept >= kPageSlots / 2) continue;
      room -= bytes;
    }
    memmove(pageData_ + to, from, bytes);
    uint32_t i = mix(list[k].key) % kPageSlots;
    while (pageIndex_[i].key != 0) i = (i + 1) % kPageSlots;
    pageIndex_[i] = {list[k].key, static_cast<uint16_t>(to / 2), static_cast<uint8_t>(list[k].uses / 2), 0};
    to += bytes;
    ++kept;
  }
  pageUsed_ = to;
  pageKeys_ = kept;
  return true;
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
  pageIndex_[i].uses = 1;
  pageIndex_[i].stamp = pageStamp_;
  ++newPageGlyphs_;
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
  pageStamp_ = static_cast<uint8_t>(pageStamp_ % 255 + 1);  // 1-255
  bool stays = keep && keptBuf_ == buf && keptCap_ == cap;
  if (stays) {
    pageUsed_ = keptUsed_;
    pageKeys_ = keptKeys_;
    // Room for the new glyphs of a page.
    if (keptUsed_ > pageCap_ * 3 / 4 || keptKeys_ > kPageSlots * 3 / 4) stays = compactPageGlyphs();
  }
  if (!stays) {
    memset(pageIndex_, 0, indexBytes);
    pageUsed_ = 0;
    pageKeys_ = 0;
  }
  keptBuf_ = keep ? buf : nullptr;
  keptCap_ = cap;
}

void CpFamily::prewarmPage(const freeink::book::Page& page) {
  if (pageIndex_ == nullptr) return;
  // The glyphs to read. First pass: their records; second: their images,
  // each with its place in the store.
  struct Want {
    uint32_t at;    // the glyph index, then the absolute file offset of the image
    uint32_t dest;  // the glyph key, then the place in the page store
    uint16_t len;   // packed bytes of the image
    uint8_t file;
    uint8_t style;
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
  for (uint16_t r = 0; r < page.runCount; ++r) {
    const freeink::book::PageTextRun& run = page.runs[r];
    const SizeFile* f = pick(run.sizePx);
    if (f == nullptr) continue;
    const uint8_t style = resolveStyle(*f, run.styleFlags & 3);
    for (uint32_t i = 0; i < run.len;) {
      const auto* u = reinterpret_cast<const uint8_t*>(run.text + i);
      uint32_t cp = u[0];
      uint32_t k = 1;
      if (run.letterSpacingQ == freeink::book::kShapedRun) {
        freeink::book::ShapedGlyph g;
        uint32_t next = i;
        if (!freeink::book::readShaped(run.text, run.len, next, &g)) break;
        cp = freeink::book::kGlyphBase + g.glyph;
        k = next - i;
      } else if (u[0] >= 0xF0 && i + 3 < run.len) {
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
      if (run.rtl) cp = freeink::book::bidi::mirror(cp);
      cp = freeink::book::monoBlock::glyphFor(cp, run.styleFlags);
      const uint32_t key = glyphKey(*f, style, cp);
      if (PageSlot* slot = findPageSlot(key)) {  // kept from an earlier page
        if (slot->stamp != pageStamp_) {
          slot->stamp = pageStamp_;
          if (slot->uses < 255) ++slot->uses;
        }
        continue;
      }
      if (n >= maxWants) continue;
      bool listed = false;
      for (size_t w = n; w > 0 && !listed; --w) listed = wants[w - 1].dest == key;
      if (listed) continue;
      Style* s = styleTables(*f, style);
      const int32_t index = s != nullptr && !s->failed ? s->glyphIndex(cp) : -1;
      if (index >= 0) wants[n++] = {static_cast<uint32_t>(index), key, 0, f->id, style};
    }
  }
  const auto fileOf = [this](uint8_t id) { return files_[id].get(); };  // sorted by id (finish)
  uint8_t chunk[2048];
  // Records: in the order of the file, those less than 64 records (1 KB)
  // apart with one read: that costs less than a second read.
  std::sort(wants, wants + n, [](const Want& a, const Want& b) {
    return a.file != b.file ? a.file < b.file : a.style != b.style ? a.style < b.style : a.at < b.at;
  });
  size_t images = 0;
  for (size_t i = 0; i < n;) {
    size_t j = i + 1;
    while (j < n && wants[j].file == wants[i].file && wants[j].style == wants[i].style &&
           wants[j].at - wants[j - 1].at < 64 && (wants[j].at - wants[i].at + 1) * 16 <= sizeof(chunk)) {
      ++j;
    }
    const SizeFile* f = fileOf(wants[i].file);
    const Style& s = f->styles[wants[i].style];
    const uint32_t first = wants[i].at;
    if (read(*f, s.glyphsAt() + first * 16, chunk, (wants[j - 1].at - first + 1) * 16, Stats::kRecords)) {
      for (size_t w = i; w < j; ++w) {
        const Want want = wants[w];
        const uint8_t* g = chunk + (want.at - first) * 16;
        const uint16_t len = rd16(g + 8);
        const uint32_t size = static_cast<uint32_t>(g[0]) * g[1];
        if (size > 0 && (len == 0 || (size + 3) / 4 != len)) continue;
        uint8_t* image = nullptr;
        if (!addPageGlyph(want.dest, g, &image) || size == 0) continue;
        // images <= w: the entry is free.
        wants[images++] = {s.bitmapsAt() + rd32(g + 12), static_cast<uint32_t>(image - pageData_), len, want.file, want.style};
      }
    }
    i = j;
  }
  n = images;
  // Images: the same, less than 1 KB apart and up to 2 KB.
  std::sort(wants, wants + n, [](const Want& a, const Want& b) {
    return a.file != b.file ? a.file < b.file : a.at < b.at;
  });
  size_t i = 0;
  while (i < n) {
    size_t j = i + 1;
    while (j < n && wants[j].file == wants[i].file && wants[j].at >= wants[j - 1].at &&
           wants[j].at < wants[j - 1].at + wants[j - 1].len + 1024 &&
           wants[j].at + wants[j].len - wants[i].at <= sizeof(chunk)) {
      ++j;
    }
    const uint32_t start = wants[i].at;
    const uint32_t len = wants[j - 1].at + wants[j - 1].len - start;
    // A single image larger than the chunk goes straight to its place.
    uint8_t* to = len <= sizeof(chunk) ? chunk : pageData_ + wants[i].dest;
    const bool ok = read(*fileOf(wants[i].file), start, to, len, Stats::kBitmaps);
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
    return f != nullptr && family_->advance16(*f, styleFlags & 3, freeink::book::monoBlock::glyphFor(codepoint, styleFlags), &a) ? a : 0;  // 1/16 px
  }
  int32_t kerning16(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) override {
    if ((styleFlags & freeink::book::kStyleMono) != 0) return 0;
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? family_->kern(*f, styleFlags & 3, left, right) : 0;  // 4.4 fixed point = 1/16 px
  }
  int16_t capHeight(uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? family_->capHeight(*f, styleFlags & 3) : 0;
  }
  bool glyphExtent(uint32_t cp, uint16_t sizePx, uint8_t styleFlags, int16_t* above, int16_t* below) override {
    const SizeFile* f = family_->pick(sizePx);
    const uint8_t* record = f != nullptr ? family_->glyphRecord(*f, styleFlags & 3, freeink::book::monoBlock::glyphFor(cp, styleFlags)) : nullptr;
    if (record == nullptr) return false;
    *above = rds16(record + 6);
    *below = static_cast<int16_t>(record[1] - *above);
    return true;
  }
  int shape(const char* text, uint32_t len, uint8_t before, uint8_t after, const char* language, uint16_t sizePx, uint8_t styleFlags,
            freeink::book::ShapedGlyph* out, uint32_t cap) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? family_->shape(*f, family_->resolveStyle(*f, styleFlags & 3), text, len, before, after, language, out, cap) : -1;
  }
  const freeink::book::WordList* wordList(int script) override {
    return family_->wordList(script);
  }
  uint16_t dropCapSize(int32_t capPx, uint16_t textPx, uint8_t styleFlags) override {
    const SizeFile* text = family_->pick(textPx);
    const SizeFile* best = nullptr;
    for (const auto& f : family_->files_) {  // from small to large
      if (text != nullptr && f->px <= text->px) continue;
      if (family_->capHeight(*f, styleFlags & 3) <= capPx + capPx / 32) best = f.get();
    }
    return best != nullptr ? static_cast<uint16_t>(best->px) : 0;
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

// --- Shaping (Indic scripts) -------------------------------------------------
//
// A .cpfont of these scripts has, for each style, a small OpenType font with the
// layout tables ("CPSH", made by CrossPoint's converter), and an image for each
// glyph at kGlyphBase + its number. engine/shaper reads the tables in place.
struct CpFamily::Shaping {
  struct Tables {
    const FontFileSource* source = nullptr;
    uint32_t key = 0;
    const uint8_t* data = nullptr;
    FontFileSource* mapped = nullptr;     // data is a copy in flash
    std::unique_ptr<uint8_t[]> owned;     // or in RAM
    ot::Face face;
    struct Planned {
      int script = -1;
      bool ok = false;
      std::unique_ptr<ot::Plan> plan;
    } plans[2];
    uint32_t used = 0;
    ~Tables() {
      if (mapped != nullptr) mapped->unmap(data);
    }
  };
  std::unique_ptr<Tables> tables[2];  // for example regular and bold
  uint32_t refused[4] = {};           // keys that cannot be used
  uint8_t refusedCount = 0;
  ot::Buffer buffer;
  std::vector<uint32_t> letters;
  std::string language;
  uint32_t clock = 0;

  // The header of the shaping part that was read last.
  const void* headOf = nullptr;
  uint32_t em = 0, bytes = 0, key = 0;

  // Shaped words: the layout asks for each word at least twice (its width,
  // then its glyphs), and texts repeat their words.
  static constexpr uint32_t kSets = 128, kGlyphs = 1024;
  struct Kept {
    uint32_t hash[2] = {};
    uint32_t at = 0;  // counts on over the end of `glyphs`: old words are overwritten
    uint8_t count = 0;
  } kept[kSets][2];
  freeink::book::ShapedGlyph glyphs[kGlyphs];
  uint32_t next = kGlyphs;
  Kept* find(const uint32_t* hash) {
    for (Kept& k : kept[hash[0] % kSets]) {
      if (k.count > 0 && k.hash[0] == hash[0] && k.hash[1] == hash[1] && next - k.at <= kGlyphs) return &k;
    }
    return nullptr;
  }
  void keep(const uint32_t* hash, const freeink::book::ShapedGlyph* from, uint32_t n) {
    if (n == 0 || n > 64) return;
    if (next % kGlyphs + n > kGlyphs) next += kGlyphs - next % kGlyphs;
    Kept* set = kept[hash[0] % kSets];
    Kept& k = set[0].count == 0 || set[0].at < set[1].at ? set[0] : set[1];
    k = Kept{{hash[0], hash[1]}, next, static_cast<uint8_t>(n)};
    std::copy(from, from + n, glyphs + next % kGlyphs);
    next += n;
  }
  void forget() {
    for (auto& set : kept) set[0].count = set[1].count = 0;
  }
};
void CpFamily::ShapingDeleter::operator()(Shaping* s) const { delete s; }

struct CpFamily::Words {
  std::unique_ptr<FontFileSource> file;
  int script = -1;
  uint32_t bytes = 0;
  uint32_t keys[freeink::book::WordList::kMaxParts] = {};
  freeink::book::WordList list;  // units is 0: not loaded
  std::unique_ptr<uint8_t[]> owned;
  uint32_t mapped = 0;  // parts that are a copy in flash
  bool tried = false;
  void release() {
    for (const uint8_t* part : list.part) {
      if (mapped > 0 && part != nullptr) file->unmap(part);
    }
    mapped = 0;
    owned.reset();
    list = {};
    tried = false;
  }
  ~Words() { release(); }
};
void CpFamily::WordsDeleter::operator()(Words* w) const { delete w; }
void CpFamily::releaseWords() {
  for (auto& w : words_) w->release();
}

namespace {
constexpr uint32_t kWordsHead = 64;                                            // before the tree
constexpr uint32_t kWordsPart = freeink::book::WordList::kPartUnits * 2;
}  // namespace

// "XOWL", u16 version, u8 script, u8 parts, u32 bytes, u32 letters of the
// longest word, u32 hash of each part
bool CpFamily::addWords(std::unique_ptr<FontFileSource> file) {
  uint8_t head[kWordsHead];
  if (file == nullptr || file->readAt(0, head, sizeof(head)) != static_cast<int32_t>(sizeof(head)) || memcmp(head, "XOWL", 4) != 0 || rd16(head + 4) != 1) {
    return false;
  }
  std::unique_ptr<Words, WordsDeleter> w(new (std::nothrow) Words());
  if (w == nullptr) return false;
  w->script = head[6];
  w->bytes = rd32(head + 8);
  w->list.longest = 0;
  const uint32_t parts = (w->bytes + kWordsPart - 1) / kWordsPart;
  if (!freeink::book::indicText::noSpaces(w->script) || w->script >= freeink::book::indicText::kScripts || w->bytes < 2 || (w->bytes & 1) != 0 ||
      parts > freeink::book::WordList::kMaxParts || parts != head[7] || file->size() != kWordsHead + w->bytes) {
    return false;
  }
  for (uint32_t k = 0; k < parts; ++k) w->keys[k] = rd32(head + 16 + 4 * k);
  fingerprint_ = (fingerprint_ ^ w->bytes) * 16777619u;  // other line ends
  file->release();
  w->file = std::move(file);
  words_.push_back(std::move(w));
  return true;
}

const freeink::book::WordList* CpFamily::wordList(int script) {
  for (auto& w : words_) {
    if (w->script != script) continue;
    if (w->tried) return w->list.units > 0 ? &w->list : nullptr;
    const uint32_t parts = (w->bytes + kWordsPart - 1) / kWordsPart;
    const auto bytesOf = [&](uint32_t k) { return k + 1 < parts ? kWordsPart : w->bytes - k * kWordsPart; };
    bool ok = true;
    // From the last part to the first: the flash gives up its oldest copies,
    // and those are the first parts. The other way, each new copy of a missing
    // part pushed out the next one.
    for (uint32_t k = parts; ok && k-- > 0;) {
      w->list.part[k] = w->file->map(kWordsHead + k * kWordsPart, bytesOf(k), w->keys[k]);
      ok = w->list.part[k] != nullptr;
      if (ok) ++w->mapped;
    }
    if (!ok) {
      w->release();
      constexpr size_t kLeave = 48 * 1024;  // for the layout
      if (memoryLeft_ == nullptr || memoryLeft_() >= w->bytes + kLeave) w->owned.reset(new (std::nothrow) uint8_t[w->bytes]);
      ok = w->owned != nullptr && w->file->readAt(kWordsHead, w->owned.get(), w->bytes) == static_cast<int32_t>(w->bytes);
      for (uint32_t k = 0; ok && k < parts; ++k) {
        w->list.part[k] = w->owned.get() + k * kWordsPart;
        uint32_t hash = 2166136261u;
        for (uint32_t i = 0; i < bytesOf(k); ++i) hash = (hash ^ w->list.part[k][i]) * 16777619u;
        ok = (hash | 1u) == w->keys[k];
      }
    }
    if (ok) w->list.units = w->bytes / 2;
    else w->release();
    w->file->release();
    w->tried = true;
    return ok ? &w->list : nullptr;
  }
  return nullptr;
}

int CpFamily::shape(const SizeFile& f, uint8_t style, const char* text, uint32_t len, uint8_t before, uint8_t after, const char* language,
                    freeink::book::ShapedGlyph* out, uint32_t cap) {
  using freeink::book::ShapedGlyph;
  const Style& st = f.styles[style & 3];
  if (st.shapingAt == 0) return -1;
  if (shaping_ == nullptr) shaping_.reset(new (std::nothrow) Shaping());
  if (shaping_ == nullptr) return tablesMissing_ = true, -1;
  Shaping& s = *shaping_;
  constexpr uint32_t kHead = 20;
  if (s.headOf != &st) {
    uint8_t head[kHead];
    // "CPSH", u16 version, u16 0, u32 px of an em * 64, u32 bytes, u32 hash of the tables
    if (!read(f, st.shapingAt, head, sizeof(head)) || memcmp(head, "CPSH", 4) != 0 || rd16(head + 4) != 2) return -1;
    s.headOf = nullptr;
    s.em = rd32(head + 8);
    s.bytes = rd32(head + 12);
    s.key = rd32(head + 16) | 1u;
    if (s.em < 64 || s.em > 512 * 64 || s.bytes < 64 || s.bytes > 512 * 1024) return -1;
    s.headOf = &st;
  }
  const uint32_t em = s.em, key = s.key;
  for (uint8_t k = 0; k < s.refusedCount; ++k) {
    if (s.refused[k] == key) return -1;
  }
  if (language == nullptr) language = "";
  if (s.language != language) {
    s.language = language;
    for (auto& t : s.tables) t.reset();
    s.forget();
  }
  uint32_t hash[2] = {2166136261u ^ em, 0x9E3779B9u ^ key};
  const auto mix = [&hash](uint8_t b) {
    hash[0] = (hash[0] ^ b) * 16777619u;
    hash[1] = (hash[1] ^ b) * 0x01000197u + (hash[1] >> 15);
  };
  mix(before);
  mix(after);
  for (uint32_t i = 0; i < len; ++i) mix(static_cast<uint8_t>(text[i]));
  if (const Shaping::Kept* k = s.find(hash); k != nullptr && k->count <= cap) {
    std::copy_n(s.glyphs + k->at % Shaping::kGlyphs, k->count, out);
    ++stats_.shapedKept;
    return k->count;
  }
  ++stats_.shaped;
  const uint32_t start = clockUs != nullptr ? clockUs() : 0;
  const int n = shapeNew(f, st, text, len, before, after, hash, out, cap);
  if (clockUs != nullptr) stats_.shapingUs += clockUs() - start;
  return n;
}

int CpFamily::shapeNew(const SizeFile& f, const Style& st, const char* text, uint32_t len, uint8_t before, uint8_t after, const uint32_t* hash,
                       freeink::book::ShapedGlyph* out, uint32_t cap) {
  using freeink::book::ShapedGlyph;
  Shaping& s = *shaping_;
  const uint32_t em = s.em, bytes = s.bytes, key = s.key;
  constexpr uint32_t kHead = 20;
  const char* language = s.language.c_str();
  const auto refuse = [&] {
    if (s.refusedCount < 4) s.refused[s.refusedCount++] = key;
    return -1;
  };

  Shaping::Tables* t = nullptr;
  for (auto& one : s.tables) {
    if (one != nullptr && one->key == key) t = one.get();
  }
  if (t == nullptr) {
    auto& slot = s.tables[0] == nullptr ? s.tables[0] : s.tables[1] == nullptr ? s.tables[1] : s.tables[s.tables[0]->used > s.tables[1]->used];
    slot.reset();
    std::unique_ptr<Shaping::Tables> made(new (std::nothrow) Shaping::Tables());
    if (made == nullptr) return tablesMissing_ = true, -1;
    made->key = key;
    made->data = f.file->map(st.shapingAt + kHead, bytes, key);
    if (made->data != nullptr) {
      made->mapped = f.file.get();
    } else {
      constexpr size_t kLeave = 24 * 1024;  // for the rest of the layout
      if (memoryLeft_ != nullptr && memoryLeft_() < bytes + kLeave) return tablesMissing_ = true, -1;
      made->owned.reset(new (std::nothrow) uint8_t[bytes]);
      if (made->owned == nullptr) return tablesMissing_ = true, -1;
      if (!read(f, st.shapingAt + kHead, made->owned.get(), bytes)) return -1;
      uint32_t hash = 2166136261u;
      for (uint32_t k = 0; k < bytes; ++k) hash = (hash ^ made->owned[k]) * 16777619u;
      if ((hash | 1u) != key) return refuse();  // a damaged file
      made->data = made->owned.get();
    }
    ot::FaceTables views;
    if (!ot::tablesFromSfnt(made->data, bytes, &views) || !made->face.init(views)) return refuse();
    slot = std::move(made);
    t = slot.get();
  }
  t->used = ++s.clock;

  s.letters.clear();
  int script = -1;
  for (uint32_t i = 0; i < len;) {
    const auto* u = reinterpret_cast<const uint8_t*>(text + i);
    uint32_t cp = u[0], n = 1;
    if (u[0] >= 0xC0 && u[0] < 0xE0 && i + 1 < len) {
      cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
      n = 2;
    } else if (u[0] >= 0xE0 && u[0] < 0xF0 && i + 2 < len) {
      cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
      n = 3;
    }
    if (script < 0) script = freeink::book::indicText::startsNumber(cp) ? freeink::book::indicText::kArabic : freeink::book::indicText::scriptOf(cp);
    s.letters.push_back(cp);
    i += n;
  }
  if (script < 0 || s.letters.size() > 250u || static_cast<uint32_t>(before) + after >= s.letters.size()) return -1;
  uint32_t probe = 0;
  static constexpr uint16_t kKa[] = {0x0915, 0x0995, 0x0A15, 0x0A95, 0x0B15, 0x0B95, 0x0C15, 0x0C95, 0x0D15, 0x0D9A,
                                     0x0E01, 0x0E81, 0x1780, 0x1000, 0x05D0, 0x0627};
  if (!t->face.nominalGlyph(kKa[script], &probe)) return -1;  // the font is for another script
  auto* p = t->plans[0].script == script ? &t->plans[0] : t->plans[1].script == script ? &t->plans[1] : nullptr;
  if (p == nullptr) {
    p = t->plans[0].script < 0 ? &t->plans[0] : &t->plans[1];
    p->plan.reset(new (std::nothrow) ot::Plan());
    if (p->plan == nullptr) return tablesMissing_ = true, -1;
    p->script = script;
    const uint32_t* tags = ot::languageTagsFor(language);
    p->ok = p->plan->load(t->face, static_cast<ot::Script>(script), tags) || p->plan->build(t->face, static_cast<ot::Script>(script), tags);
  }
  if (!p->ok) return -1;

  ot::Scale scale;
  scale.set(static_cast<int32_t>(em), (em + 32) >> 6, t->face.upem());
  ot::RunContext context;
  context.before = before;
  context.after = after;
  context.leftToRight = freeink::book::indicText::startsNumber(s.letters[0]);
  if (!ot::shape(t->face, scale, *p->plan, s.letters.data(), static_cast<unsigned>(s.letters.size()), s.buffer, context)) return -1;
  const auto px = [](int32_t v) { return v >= 0 ? (v + 32) >> 6 : -((-v + 32) >> 6); };
  const auto byte = [](int32_t v) { return static_cast<int8_t>(v < -127 ? -127 : v > 127 ? 127 : v); };
  uint32_t n = 0;
  for (unsigned k = 0; k < s.buffer.len(); ++k) {
    const uint32_t glyph = s.buffer.info[k].codepoint;
    if (n >= cap || glyph > freeink::book::kMaxShapedGlyph) return -1;
    const int32_t advance = (s.buffer.pos[k].xAdvance + 2) >> 2;  // 26.6 to 1/16 px
    out[n++] = ShapedGlyph{static_cast<uint16_t>(glyph), static_cast<int16_t>(advance < 0 ? 0 : advance > 8191 ? 8191 : advance),
                           byte(px(s.buffer.pos[k].xOffset)), byte(-px(s.buffer.pos[k].yOffset)),
                           k == 0 || s.buffer.info[k].syllable != s.buffer.info[k - 1].syllable};
  }
  s.keep(hash, out, n);
  return static_cast<int>(n);
}

CpFamily::CpFamily() = default;  // each cache is made on its first use
CpFamily::~CpFamily() {
  for (ClassTables* c : classTables_) delete c;
}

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
    st.shapingAt = rd32(t + 28);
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
    if (n.size() > 6 && n.compare(n.size() - 6, 6, ".words") == 0) {
      if (FILE* fp = fopen((dir + "/" + n).c_str(), "rb")) addWords(std::make_unique<HostFontFile>(fp));
    }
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

int16_t CpFamily::capHeight(const SizeFile& f, uint8_t style) {
  int16_t& kept = f.capHeight[style];
  if (kept == 0) {
    const uint8_t* record = glyphRecord(f, style, 'H');
    kept = record != nullptr ? rds16(record + 6) : 0;
  }
  return kept;
}

// The nearest file, but at most 10 % too large: a letter that is a little too
// small is less visible than one that is too large. None: the smallest file.
const CpFamily::SizeFile* CpFamily::pick(uint16_t sizePx) const {
  // Asked for every character, with two sizes in turn (the text's and 28).
  for (const Picked& p : picked_) {
    if (p.sizePx == sizePx && p.file != nullptr) return p.file;
  }
  const SizeFile* best = nullptr;
  for (const auto& f : files_) {
    if (best != nullptr && f->px * 10 > sizePx * 11) continue;  // files_ is sorted: the first one is the smallest
    if (best == nullptr || std::abs(f->px - sizePx) <= std::abs(best->px - sizePx)) best = f.get();
  }
  picked_[nextPicked_] = {sizePx, best};
  nextPicked_ = static_cast<uint8_t>((nextPicked_ + 1) % 4);
  return best;
}

int CpFamily::pickedPx(uint16_t sizePx) const {
  const SizeFile* f = pick(sizePx);
  return f != nullptr ? f->px : 0;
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
    for (const auto& s : f->styles) {
      if (!s.layout) continue;
      n += sizeof(LayoutTables);
      for (const auto& p : s.layout->pages) n += p ? LayoutTables::kPage * sizeof(int16_t) : 0;
    }
  }
  for (const ClassTables* c : classTables_) {
    n += sizeof(ClassTables);
    for (const auto& p : c->pages) n += p ? sizeof(ClassTables::Page) : 0;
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
