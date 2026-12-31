#include "CpFont.h"

#include <OtShaper.h>
#include <text/Vertical.h>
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
  uint32_t lastUse = 0;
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

const CpFamily::SharedTables* CpFamily::loadFaceTables(uint8_t style, uint8_t member) {
  const SizeFile* f = pick(28, member);
  const Style* s = f != nullptr ? styleTables(*f, style) : nullptr;
  return faceTables_[member][style & 3] = s != nullptr ? s->tables : nullptr;
}

void CpFamily::releaseTables(Style& s) {
  for (auto& member : faceTables_) {
    for (auto& t : member) t = nullptr;
  }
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
  std::unique_ptr<FontFileSource> file;  // with its styles: nullptr until ready()
  std::unique_ptr<Style[]> styles;       // 4
  uint8_t id = kNoId;
  uint8_t member = 0;  // 0: the main font
  int16_t pt = 0;
  int16_t px = 0;  // pt at 150 DPI
  uint16_t flags = 0;
  uint32_t bytes = 0;  // FontFileSource::size
  bool draws = false;  // FontFileSource::drawsImages
  mutable int16_t capHeight[4] = {};  // of a style, when it was asked for
  mutable bool open = true;      // the file handle is open (addFile opened it)
  mutable uint32_t lastRead = 0;
};

// The character table answers this; no glyph record is read. `cp`: as in the font.
bool CpFamily::memberHas(uint8_t member, uint8_t style, uint32_t cp) {
  const SharedTables* t = faceTables(style, member);
  if (t == nullptr) return false;
  if (cp < SharedTables::kQuick) return (t->quick[cp / 32] >> (cp % 32) & 1) != 0;
  const SizeFile* f = pick(28, member);
  return f->styles[resolveStyle(*f, style)].glyphIndex(cp) >= 0;
}

int32_t CpFamily::indexOf(const SizeFile& f, uint8_t style, const Style& s, uint32_t cp) const {
  namespace kinds = freeink::book::letterKinds;
  if ((cp & kinds::kFormBits) != 0) {
    const uint32_t region = (cp & kinds::kFormJapanese) != 0 ? static_cast<uint32_t>(kinds::kJapan) : region_;
    const uint32_t letter = cp & ~kinds::kFormBits;
    const int32_t normal = s.glyphIndex(letter);
    if (normal < 0) return normal;
    // No Chinese character has a form of its own for vertical lines.
    const bool upright = (cp & kinds::kFormUpright) != 0 && !(letter >= 0x3400 && letter <= 0x9FFF);
    const int32_t index = f.file->form(style, static_cast<uint32_t>(normal), region, upright);
    return index >= 0 ? index : normal;
  }
  return s.glyphIndex(cp);
}

int CpFamily::memberOf(int kind) {
  int8_t& m = memberOf_[kind];
  if (m == kNotAsked && most_ < members_) return 0;  // no room for one more
  if (m == kNotAsked) {
    if (!onKind || kindPrint_[kind] == 0) return m = 0;
    if (askingKind_) return 0;
    askingKind_ = true;
    if (asked_.count < freeink::book::letterKinds::kKinds) asked_.kinds[asked_.count++] = static_cast<uint8_t>(kind);
    const KindFont font = onKind(kind);
    askingKind_ = false;
    if (font == KindFont::Later) wanted_ |= 1u << kind;
    if (font == KindFont::NoMemory) {  // m stays: with more memory, the next question can have another answer
      tablesMissing_ = true;
      return 0;
    }
    if (m == kNotAsked) m = 0;  // endBackup() did not set it
  }
  return m <= most_ ? m : 0;
}

// The one place that decides which font draws a letter. The answer depends only
// on the fonts and the letter, not on what was asked before: a chapter must get
// the same pages each time.
uint8_t CpFamily::memberFor(uint8_t style, uint32_t cp, bool* found) {
  namespace kinds = freeink::book::letterKinds;
  cp &= ~kinds::kFormBits;
  const uint32_t inFont = kinds::inFont(cp);
  const bool shaped = cp >= kinds::kShapedFonts && cp < kinds::kInJapanese;
  int kind = kinds::of(cp);
  if (kind == kinds::kChinese && region_ == kinds::kKorea) kind = kinds::kKorean;
  // A shaped letter: the font that has the letters of the script.
  bool main = memberHas(0, style, shaped ? kinds::probe(kind) : inFont);
  *found = true;
  if (kind == kinds::kOther) {
    if (main || !kinds::hasPicture(cp)) return *found = main, 0;
  } else {
    // A danda that stands alone, or an accent: each Indic font has it. The answer
    // must not depend on the fonts that are in use by now.
    if (kinds::isShared(cp) && !main) {
      int first = 0;
      while (first < 9 && kindPrint_[first] == 0) ++first;
      for (const int k : {static_cast<int>(sharedKind_), 0, first}) {
        if (k < 0 || kindPrint_[k] == 0) continue;
        used_ |= 1u << k;
        const auto m = static_cast<uint8_t>(memberOf(k));
        if (m > 0 && memberHas(m, style, inFont)) return m;
      }
    }
    used_ |= 1u << kind;
    if (main && (chosen_ >> kind & 1) == 0) return 0;
    const auto m = static_cast<uint8_t>(memberOf(kind));
    if (m > 0 && memberHas(m, style, shaped ? kinds::probe(kind) : inFont)) return m;
    if (main || shaped) return *found = main, 0;
  }
  used_ |= 1u << kinds::kOther;
  const auto m = static_cast<uint8_t>(memberOf(kinds::kOther));
  if (m > 0 && memberHas(m, style, inFont)) return m;
  // The font for other languages can be one that a reader chose, without the arrow of a
  // note (Noto Serif). The last font has the common signs.
  if (kindPrint_[kinds::kLast] != 0) {
    used_ |= 1u << kinds::kLast;
    const auto last = static_cast<uint8_t>(memberOf(kinds::kLast));
    if (last > 0 && memberHas(last, style, inFont)) return last;
  }
  for (int k = kinds::kChinese; k <= kinds::kJapanese && kinds::isSign(inFont); ++k) {
    used_ |= 1u << k;
    const auto han = static_cast<uint8_t>(memberOf(k));
    if (han > 0 && memberHas(han, style, inFont)) return han;
  }
  *found = false;
  return 0;
}

CpFamily::Letter CpFamily::letterFor(uint16_t sizePx, uint8_t style, uint32_t cp) {
  bool found = true;
  const uint8_t m = cp < 0x80 ? 0 : memberFor(style, cp, &found);
  namespace kinds = freeink::book::letterKinds;
  const SizeFile* f = pick(sizePx, m);
  const uint32_t upright = cp & kinds::kFormUpright, inFont = kinds::inFont(cp & ~kinds::kFormBits);
  if (f == nullptr || (f->flags & kHasForms) == 0 || !kinds::hasForms(inFont)) return {f, inFont};
  const uint32_t form = (cp & ~kinds::kFormBits) >= kinds::kInJapanese ? kinds::kFormJapanese : region_ != 0 ? kinds::kFormBook : 0;
  return {f, inFont | upright | form};
}

bool CpFamily::beginBackup() {
  if (members_ >= kMembers || files_.empty()) return false;
  adding_ = members_++;
  return true;
}

void CpFamily::endBackup(uint32_t kinds) {
  const uint8_t member = adding_;
  adding_ = 0;
  // The numbers of the files that are in use stay: the new ones come behind.
  const auto first = std::find_if(files_.begin(), files_.end(), [&](const auto& f) { return f->member == member; });
  if (first == files_.end()) return;  // an empty member: nobody asks it
  for (auto f = first; f != files_.end(); ++f) {  // each opens again on its first read
    if ((*f)->file) (*f)->file->release();
    (*f)->open = false;
  }
  std::sort(first, files_.end(), [](const auto& a, const auto& b) { return a->px < b->px; });
  for (auto& f : files_) {
    if (f->file) giveId(*f);
  }
  for (int k = 0; k < freeink::book::letterKinds::kKinds; ++k) {
    if ((kinds >> k & 1) != 0) memberOf_[k] = static_cast<int8_t>(member);
  }
}

void CpFamily::setLanguage(const char* language) {
  static constexpr struct {
    char language[3];
    int8_t script;
  } kScripts[] = {{"hi", 0}, {"mr", 0}, {"ne", 0}, {"sa", 0}, {"bn", 1}, {"as", 1}, {"pa", 2}, {"gu", 3}, {"or", 4}, {"ta", 5}, {"te", 6}, {"kn", 7}, {"ml", 8}, {"si", 9}};
  const auto is = [language](const char* two) {
    return language != nullptr && (language[0] | 0x20) == two[0] && (language[1] | 0x20) == two[1] && (language[2] == 0 || language[2] == '-' || language[2] == '_');
  };
  if (const uint8_t region = freeink::book::letterKinds::regionOf(language); region != region_) {
    region_ = region;  // the same number is another glyph now
    forgetForms();
  }
  sharedKind_ = -1;
  for (const auto& s : kScripts) sharedKind_ = is(s.language) ? s.script : sharedKind_;
}

void CpFamily::setKindFont(int kind, uint32_t print, bool chosen) {
  kindPrint_[kind] = print;
  chosen_ = (chosen_ & ~(1u << kind)) | (chosen && print != 0 ? 1u << kind : 0u);
}

uint32_t CpFamily::kindsPrint(uint32_t kinds) const {
  uint32_t h = 2166136261u;
  for (int k = 0; k < freeink::book::letterKinds::kKinds; ++k) {
    if ((kinds >> k & 1) == 0) continue;
    h = (h ^ static_cast<uint32_t>(k)) * 16777619u;
    h = (h ^ kindPrint_[k]) * 16777619u;
    h = (h ^ (chosen_ >> k & 1)) * 16777619u;
    if (k == freeink::book::letterKinds::kOther) h = (h ^ kindPrint_[freeink::book::letterKinds::kLast]) * 16777619u;
    if (k < freeink::book::indicText::kScripts && wordsPrint_[k] != 0) h = (h ^ wordsPrint_[k]) * 16777619u;  // other line ends
  }
  return h;
}

void CpFamily::loadKinds(const Asked& asked) {
  for (uint8_t k = 0; k < asked.count && k < freeink::book::letterKinds::kKinds; ++k) {
    if (asked.kinds[k] < freeink::book::letterKinds::kKinds) memberOf(asked.kinds[k]);
  }
}

uint32_t CpFamily::cachePrint() const {
  uint32_t h = fingerprint_ ^ region_ * 0x9E3779B1u;  // the same letter has another picture in each region
  for (const auto& f : files_) {  // the reading font too: fingerprint_ says nothing about its pictures
    h = (h ^ f->bytes) * 16777619u;
    h = (h ^ (static_cast<uint32_t>(f->pt) | static_cast<uint32_t>(f->member) << 8)) * 16777619u;
  }
  return h;
}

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
    for (uint32_t k = 0; k < 4 && f->styles; ++k) {
      releaseTables(f->styles[k]);
      dropLayout(f->styles[k]);
    }
  }
}

void CpFamily::beginLayout() {
  drawOnly_ = false;
  tablesMissing_ = false;
  std::vector<GlyphSlot>().swap(glyphCache_);  // the next lookup makes the full cache
}

void CpFamily::pauseLayout() {
  shaping_.reset();
  if (memoryLeft_ == nullptr || memoryLeft_() > kMemoryForPause) return;
  // Short of memory: the pages that are drawn now need it more. The caches fill again.
  std::vector<GlyphSlot>().swap(glyphCache_);
  std::vector<KernSlot>().swap(kernCache_);
  std::vector<ClassSlot>().swap(classCache_);
  kernRows_.reset();
}

void CpFamily::endLayout() {
  drawOnly_ = true;
  shaping_.reset();
  releaseWords();
  for (auto& f : files_) {
    for (uint32_t k = 0; k < 4 && f->styles; ++k) dropLayout(f->styles[k]);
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

constexpr uint32_t kCachesVersion = 4;

struct CachesHeader {
  char magic[4];
  uint32_t version;
  uint32_t fonts;    // the family's fingerprint
  uint32_t sizes[4]; // of the parts, in bytes: a build with other sizes does not use the file
  uint32_t count;    // layout tables, or glyphs
  uint8_t slots[64];  // which size has which number (CpFamily::idsOut)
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
  CachesHeader h{{'X', 'O', 'F', 'C'}, kCachesVersion, cachePrint(), {}, 0, {}};
  idsOut(h.slots);
  h.sizes[0] = static_cast<uint32_t>(glyphCache_.size() * sizeof(GlyphSlot));
  h.sizes[1] = static_cast<uint32_t>(kernCache_.size() * sizeof(KernSlot));
  h.sizes[2] = static_cast<uint32_t>(classCache_.size() * sizeof(ClassSlot));
  h.sizes[3] = kTablesFormat;
  for (const auto& f : files_) {
    for (uint32_t k = 0; k < 4 && f->styles; ++k) h.count += f->styles[k].layout ? 1 : 0;
  }
  bool ok = write(&h, sizeof(h)) && write(glyphCache_.data(), h.sizes[0]) && write(kernCache_.data(), h.sizes[1]) &&
            write(classCache_.data(), h.sizes[2]);
  for (const auto& f : files_) {
    for (uint32_t k = 0; k < 4 && f->styles; ++k) {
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
      h.fonts != cachePrint() || h.sizes[0] != kGlyphCacheSlots * sizeof(GlyphSlot) ||
      h.sizes[1] != kKernCacheSlots * sizeof(KernSlot) || h.sizes[2] != kClassCacheSlots * sizeof(ClassSlot) ||
      h.sizes[3] != kTablesFormat || h.count > kMaxLoadedStyles || !idsIn(h.slots)) {
    return false;
  }
  if (!roomFor(h.sizes[0] + h.sizes[1] + h.sizes[2])) return tablesMissing_ = false;  // they fill again, one after the other
  glyphCache_.resize(kGlyphCacheSlots);
  kernCache_.resize(kKernCacheSlots);
  classCache_.resize(kClassCacheSlots);
  uint32_t at = sizeof(h);
  bool ok = read(at, glyphCache_.data(), h.sizes[0]) && read(at + h.sizes[0], kernCache_.data(), h.sizes[1]) &&
            read(at + h.sizes[0] + h.sizes[1], classCache_.data(), h.sizes[2]);
  at += h.sizes[0] + h.sizes[1] + h.sizes[2];
  for (uint32_t k = 0; k < h.count && ok; ++k) {
    TablesHeader t;
    ok = read(at, &t, sizeof(t)) && t.file < kIds && byId_[t.file] != nullptr && ready(*byId_[t.file]) && t.style < 4;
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
    Style& s = byId_[t.file]->styles[t.style];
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
      for (uint32_t k = 0; k < 4 && f->styles; ++k) dropLayout(f->styles[k]);
    }
  }
  freeUnusedClasses();
  return ok;
}

bool CpFamily::savePageGlyphs(const WriteFn& write) {
  if (keptBuf_ == nullptr || pageIndex_ != nullptr) return false;
  const uint32_t indexBytes = kPageSlots * sizeof(PageSlot);
  CachesHeader h{{'X', 'O', 'P', 'G'}, kCachesVersion, cachePrint(),
                       {indexBytes, static_cast<uint32_t>(keptCap_), static_cast<uint32_t>(keptUsed_), pageStamp_}, keptKeys_, {}};
  idsOut(h.slots);
  if (!write(&h, sizeof(h)) || !write(keptBuf_, indexBytes + static_cast<uint32_t>(keptUsed_))) return false;
  newPageGlyphs_ = 0;
  return true;
}

bool CpFamily::loadPageGlyphs(uint8_t* buf, size_t cap, const ReadFn& read) {
  const uint32_t indexBytes = kPageSlots * sizeof(PageSlot);
  CachesHeader h;
  if (!read(0, &h, sizeof(h)) || memcmp(h.magic, "XOPG", 4) != 0 || h.version != kCachesVersion ||
      h.fonts != cachePrint() || h.sizes[0] != indexBytes || h.sizes[1] != cap || cap < indexBytes ||
      h.sizes[2] > cap - indexBytes || h.count >= kPageSlots || !idsIn(h.slots) || !read(sizeof(h), buf, indexBytes + h.sizes[2])) {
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

// The tools that draw a letter take 3 to 5 KB, and each font keeps its own.
void CpFamily::drawWith(uint8_t member) {
  if (member != drawing_ && memoryLeft_ != nullptr && memoryLeft_() < kMemoryForDrawing) releaseFiles(member);
  drawing_ = member;
}

void CpFamily::releaseFiles(uint8_t but) {
  for (auto& f : files_) {
    if (f->member == but) continue;
    if (f->file) f->file->release();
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
  if (s.tables != nullptr) s.tables->lastUse = ++useClock_;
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
  if (found == nullptr && ok && !roomForCharacters(sizeof(SharedTables) + s.intervalCount * 12u + s.ligatureCount * 8u)) {
    tablesMissing_ = true;
    return nullptr;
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
    found->lastUse = ++useClock_;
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
      for (uint32_t k = 0; k < 4 && file->styles; ++k) {
        Style& other = file->styles[k];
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
  // Never 0: codepoints are below 0x180000, with the form above them.
  static_assert(kIds <= 64, "the number of a file has 6 bits");
  return (static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24 | (cp & 0xFFFFFF)) + 1;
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
  // All forms of a Chinese character are equally wide. Quotes and dashes are not.
  if ((cp & 0x1FFFFF) >= 0x2E80) cp &= ~freeink::book::letterKinds::kFormBits;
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
    if (!roomFor((drawOnly_ ? kDrawGlyphSlots : kGlyphCacheSlots) * sizeof(GlyphSlot))) return nullptr;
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
  const int32_t index = indexOf(f, id, *s, cp);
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

bool CpFamily::imageRecord(const SizeFile& f, uint8_t style, uint32_t cp, uint8_t* record) {
  if (f.draws) {
    const uint8_t id = resolveStyle(f, style);
    Style* s = styleTables(f, id);
    const int32_t index = s != nullptr && !s->failed ? indexOf(f, id, *s, cp) : -1;
    if (index < 0) return false;
    drawWith(f.member);
    return f.file->image(id, static_cast<uint32_t>(index), record);
  }
  const uint8_t* g = glyphRecord(f, style, cp);
  if (g == nullptr) return false;
  memcpy(record, g, 16);  // the cache slot may move on the next read
  return true;
}

int8_t CpFamily::kern(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right) {
  if (left > 0xFFFF || right > 0xFFFF) return 0;  // the classes have 16 bits
  const Style& have = f.styles[resolveStyle(f, style)];
  if (have.leftClasses == 0 || have.rightClasses == 0) return 0;  // no tables for a font without kerning
  Style* s = layoutTables(f, style);
  if (s == nullptr || s->leftClasses == 0 || s->rightClasses == 0) return 0;
  const uint8_t l = kernClass(f, *s, true, left);
  const uint8_t r = kernClass(f, *s, false, right);
  if (l == 0 || r == 0) return 0;
  const uint32_t key = static_cast<uint32_t>(f.id) << 26 | static_cast<uint32_t>(resolveStyle(f, style)) << 24 |
                       static_cast<uint32_t>(l) << 8 | r;
  const uint32_t pair = static_cast<uint32_t>(l) << 8 | r, styleId = resolveStyle(f, style), fileId = f.id;
  if (kernCache_.empty() && !roomFor(kKernCacheSlots * sizeof(KernSlot))) return 0;
  if (kernCache_.empty()) kernCache_.assign(kKernCacheSlots, KernSlot{0, 0, 0, 0, 0});
  bool hit = false;
  KernSlot* slot = nullptr;
  if (fileId < 32) {  // the cache has 5 bits for the file: the others read their row
    slot = &way4Of(kernCache_, mix(key), [&](const KernSlot& s) {
      return s.pair == pair && s.style == styleId && s.file == fileId;
    }, &hit);
  }
  if (hit) {
    ++stats_.kernHits;
    return slot->value;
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
  if (slot != nullptr) {
    slot->pair = pair;
    slot->style = styleId;
    slot->file = fileId & 31u;
    slot->value = v;
  }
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
  if (classCache_.empty() && !roomFor(kClassCacheSlots * sizeof(ClassSlot))) return 0;
  if (classCache_.empty()) classCache_.assign(kClassCacheSlots, ClassSlot{0, 0, 0, 0, 0, 0});
  const uint32_t file = f.id, style = static_cast<uint32_t>(&s - f.styles.get()), side = left ? 1 : 0;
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
  return ps != nullptr ? stored(ps->offset * 2u) : nullptr;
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
  if (pageKeys_ >= kPageSlots - 1) return false;
  uint32_t offset = static_cast<uint32_t>(pageUsed_);
  if (pageUsed_ + bytes > pageDataCap_) {
    if (wants_ == nullptr || pageCap_ > kMoreFrom || bytes > kMoreBlock) return false;
    if (moreUsed_ % kMoreBlock + bytes > kMoreBlock) moreUsed_ += kMoreBlock - moreUsed_ % kMoreBlock;
    const uint32_t block = static_cast<uint32_t>(moreUsed_ / kMoreBlock);
    if (block >= kMoreBlocks) return false;
    if (!more_[block]) {
      if (memoryLeft_ != nullptr && memoryLeft_() < kMemoryForMore + kMoreBlock) return false;
      more_[block].reset(new (std::nothrow) uint8_t[kMoreBlock]);
      if (!more_[block]) return false;
    }
    offset = kMoreFrom + static_cast<uint32_t>(moreUsed_);
  }
  uint32_t i = mix(key) % kPageSlots;
  while (pageIndex_[i].key != 0) i = (i + 1) % kPageSlots;
  pageIndex_[i].key = key;
  pageIndex_[i].offset = static_cast<uint16_t>(offset / 2);
  pageIndex_[i].uses = 1;
  pageIndex_[i].stamp = pageStamp_;
  ++newPageGlyphs_;
  memcpy(stored(offset), record, 8);
  *image = stored(offset) + 8;
  (offset < kMoreFrom ? pageUsed_ : moreUsed_) += (bytes + 1) & ~1u;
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
  uint8_t record[16];
  if (!imageRecord(f, style, cp, record)) return nullptr;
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
  lettersMissing_ = false;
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
    const uint32_t shapedBase = run.letterSpacingQ == freeink::book::kShapedRun ? freeink::book::letterKinds::shapedBase(run.text, run.len) : 0;
    for (uint32_t i = 0; i < run.len;) {
      const auto* u = reinterpret_cast<const uint8_t*>(run.text + i);
      uint32_t cp = u[0];
      uint32_t k = 1;
      if (run.letterSpacingQ == freeink::book::kShapedRun) {
        freeink::book::ShapedGlyph g;
        uint32_t next = i;
        if (!freeink::book::readShaped(run.text, run.len, next, &g)) break;
        cp = shapedBase + g.glyph;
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
      const uint32_t standing = freeink::book::vertical::number(cp, page.vertical && !run.combine) & freeink::book::letterKinds::kFormUpright;
      cp = freeink::book::monoBlock::glyphFor(cp, run.styleFlags) | standing;
      const Letter letter = letterFor(run.combine ? freeink::book::vertical::combinedSize(run.sizePx, run.len) : run.sizePx, run.styleFlags & 3, cp);
      const SizeFile* f = letter.file;
      if (f == nullptr) break;
      cp = letter.cp;
      const uint8_t style = resolveStyle(*f, run.styleFlags & 3);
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
      const int32_t index = s != nullptr && !s->failed ? indexOf(*f, style, *s, cp) : -1;
      if (index >= 0) wants[n++] = {static_cast<uint32_t>(index), key, 0, f->id, style};
    }
  }
  const auto fileOf = [this](uint8_t id) { return byId_[id]; };
  uint8_t chunk[2048];
  // Records: in the order of the file, those less than 64 records (1 KB)
  // apart with one read: that costs less than a second read.
  std::sort(wants, wants + n, [](const Want& a, const Want& b) {
    return a.file != b.file ? a.file < b.file : a.style != b.style ? a.style < b.style : a.at < b.at;
  });
  size_t images = 0;
  const auto place = [&](const Want want, const uint8_t* g) {
    const Style& s = fileOf(want.file)->styles[want.style];
    const uint16_t len = rd16(g + 8);
    const uint32_t size = static_cast<uint32_t>(g[0]) * g[1];
    if (size > 0 && (len == 0 || (size + 3) / 4 != len)) return;
    uint8_t* image = nullptr;
    if (!addPageGlyph(want.dest, g, &image) || size == 0) return;
    // images <= the number of the glyph: the entry is free.
    wants[images++] = {s.bitmapsAt() + rd32(g + 12), static_cast<uint32_t>(findPageSlot(want.dest)->offset) * 2u + 8, len, want.file, want.style};
  };
  for (size_t i = 0; i < n;) {
    size_t j = i + 1;
    if (const SizeFile* f = fileOf(wants[i].file); f->draws) {
      // A font that draws its letters: the new ones together, then all records.
      // prepare() keeps the records that it finds for image().
      uint32_t index[FontFileSource::kTogether];
      uint32_t count = 0;
      const Want first = wants[i];
      for (j = i; j < n && count < FontFileSource::kTogether && wants[j].file == first.file && wants[j].style == first.style; ++j) {
        index[count++] = wants[j].at;
      }
      drawWith(f->member);
      f->file->prepare(first.style, index, count);
      for (; i < j; ++i) {
        uint8_t record[16];
        const Want want = wants[i];
        if (f->file->image(want.style, want.at, record)) place(want, record);
        else lettersMissing_ = true;
      }
      continue;
    }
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
        place(want, chunk + (want.at - first) * 16);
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
    uint8_t* to = len <= sizeof(chunk) ? chunk : stored(wants[i].dest);
    const bool ok = read(*fileOf(wants[i].file), start, to, len, Stats::kBitmaps);
    if (!ok) keptBuf_ = nullptr;  // blank on this page; read again for the next one
    for (size_t w = i; w < j; ++w) {
      if (!ok) memset(stored(wants[w].dest), 0, wants[w].len);
      else if (to == chunk) memcpy(stored(wants[w].dest), chunk + (wants[w].at - start), wants[w].len);
    }
    i = j;
  }
  pageDataCap_ = pageCap_;  // the request list is no longer needed
}

// Takes the glyphs in the blocks of the heap out of the index, and frees them.
bool CpFamily::dropMore() {
  uint32_t kept = 0;
  std::unique_ptr<PageSlot[]> list(new (std::nothrow) PageSlot[kPageSlots]);
  if (list && pageIndex_ != nullptr) {
    for (uint32_t i = 0; i < kPageSlots; ++i) {
      if (pageIndex_[i].key != 0 && pageIndex_[i].offset * 2u < kMoreFrom) list[kept++] = pageIndex_[i];
    }
    memset(pageIndex_, 0, kPageSlots * sizeof(PageSlot));
    for (uint32_t k = 0; k < kept; ++k) {
      uint32_t i = mix(list[k].key) % kPageSlots;
      while (pageIndex_[i].key != 0) i = (i + 1) % kPageSlots;
      pageIndex_[i] = list[k];
    }
    pageKeys_ = kept;
  }
  for (auto& block : more_) block.reset();
  moreUsed_ = 0;
  return list != nullptr;
}

void CpFamily::endPageGlyphs() {
  if (moreUsed_ > 0 && !dropMore()) keptBuf_ = nullptr;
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

  bool hasGlyph(uint32_t codepoint) const override {
    bool found = false;
    family_->memberFor(style_, codepoint, &found);
    return found;
  }
  int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t) override {
    const Letter l = family_->letterFor(sizePx, style_, codepoint);
    int16_t a = 0;
    return l.file != nullptr && family_->advance16(*l.file, style_, l.cp, &a) ? static_cast<int16_t>((a + 8) >> 4) : 0;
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
    const Letter a = family_->letterFor(sizePx, style_, left), b = family_->letterFor(sizePx, style_, right);
    if (a.file == nullptr || a.file != b.file) return 0;
    const int v = family_->kern(*a.file, style_, a.cp, b.cp);  // 4.4 fixed point
    return static_cast<int16_t>(v >= 0 ? (v + 8) >> 4 : -((-v + 8) >> 4));
  }
  const freeink::font::GlyphBitmap* rasterize(uint32_t codepoint, uint16_t sizePx) override {
    const Letter letter = family_->letterFor(sizePx, style_, codepoint);
    const SizeFile* f = letter.file;
    if (f == nullptr) return nullptr;
    codepoint = letter.cp;
    // From the page store when the glyph is there (or fits): the record and
    // the packed image. Else from the caches.
    uint8_t copy[16];
    const uint8_t* record = family_->pageGlyph(*f, style_, codepoint);
    const uint8_t* stored = record != nullptr ? record + 8 : nullptr;
    const uint8_t* packed = stored;
    if (record == nullptr) {
      if (!family_->imageRecord(*f, style_, codepoint, copy)) return nullptr;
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
    bitmap_.yoff = static_cast<int16_t>(-topOf(rds16(record + 6)));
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
    if ((codepoint & freeink::book::letterKinds::kFormUpright) != 0) {
      const bool upright = stands(codepoint, sizePx, styleFlags);
      codepoint &= ~freeink::book::letterKinds::kFormBits;
      if (!upright) return advance16(codepoint, sizePx, styleFlags);  // a quote without a form for it lies on its side
      return std::max<int32_t>(advance16(codepoint, sizePx, styleFlags), sizePx * 16);  // one em, also for a letter that is narrow in a horizontal line
    }
    codepoint = freeink::book::monoBlock::glyphFor(codepoint, styleFlags);
    const Letter l = family_->letterFor(sizePx, styleFlags & 3, codepoint);
    int16_t a = 0;
    return l.file != nullptr && family_->advance16(*l.file, styleFlags & 3, l.cp, &a) ? a : 0;  // 1/16 px
  }
  bool drawn16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags, int32_t* advance, int32_t* beside) override {
    const Letter l = family_->letterFor(sizePx, styleFlags & 3, codepoint);
    if (l.file == nullptr) return false;
    uint8_t copy[16];
    const uint8_t* record = family_->pageGlyph(*l.file, styleFlags & 3, l.cp);
    if (record == nullptr) {
      if (!family_->imageRecord(*l.file, styleFlags & 3, l.cp, copy)) return false;
      record = copy;
    }
    *advance = rds16(record + 2);
    *beside = besideOf(rds16(record + 6));
    return true;
  }
  int32_t kerning16(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) override {
    if ((styleFlags & freeink::book::kStyleMono) != 0) return 0;
    const Letter a = family_->letterFor(sizePx, styleFlags & 3, left), b = family_->letterFor(sizePx, styleFlags & 3, right);
    return a.file != nullptr && a.file == b.file ? family_->kern(*a.file, styleFlags & 3, a.cp, b.cp) : 0;  // 4.4 fixed point = 1/16 px
  }
  bool stands(uint32_t number, uint16_t sizePx, uint8_t styleFlags) override {
    namespace kinds = freeink::book::letterKinds;
    if ((number & kinds::kFormUpright) == 0) return false;
    const uint32_t cp = number & ~kinds::kFormBits;
    if (freeink::book::vertical::wayOf(cp) == freeink::book::vertical::kStands) return true;
    // Chinese has the colon upright, Japanese on its side.
    if ((cp == 0xFF1A || cp == 0xFF1B) && (styleFlags & freeink::book::kStyleJapanese) == 0 && family_->region_ != kinds::kJapan) return true;
    for (const Asked& a : asked_) {
      if (a.number == number && a.sizePx == sizePx && a.style == styleFlags) return a.stands;
    }
    const Letter l = family_->letterFor(sizePx, styleFlags & 3, kinds::kFormUpright | freeink::book::monoBlock::glyphFor(cp, styleFlags));
    bool found = false;
    if (l.file != nullptr && (l.cp & kinds::kFormUpright) != 0) {
      const uint8_t id = family_->resolveStyle(*l.file, styleFlags & 3);
      const Style* s = family_->styleTables(*l.file, id);
      found = s != nullptr && !s->failed && family_->indexOf(*l.file, id, *s, l.cp) != family_->indexOf(*l.file, id, *s, l.cp & ~kinds::kFormUpright);
    }
    asked_[nextAsked_++ % (sizeof(asked_) / sizeof(asked_[0]))] = {number, sizePx, styleFlags, found};
    return found;
  }
  bool inMiddle(uint32_t cp, uint16_t sizePx, uint8_t styleFlags) override {
    namespace kinds = freeink::book::letterKinds;
    const Letter l = family_->letterFor(sizePx, styleFlags & 3, freeink::book::monoBlock::glyphFor(cp, styleFlags));
    if (l.file == nullptr) return false;
    const uint32_t region = (l.cp & kinds::kFormJapanese) != 0 ? static_cast<uint32_t>(kinds::kJapan) : (l.cp & kinds::kFormBook) != 0 ? family_->region_ : 0u;
    return l.file->file->inMiddle(family_->resolveStyle(*l.file, styleFlags & 3), l.cp & ~kinds::kFormBits, region);
  }
  int16_t capHeight(uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? family_->capHeight(*f, styleFlags & 3) : 0;
  }
  bool glyphExtent(uint32_t cp, uint16_t sizePx, uint8_t styleFlags, int16_t* above, int16_t* below) override {
    cp = freeink::book::monoBlock::glyphFor(cp, styleFlags);
    const Letter l = family_->letterFor(sizePx, styleFlags & 3, cp);
    uint8_t record[16];
    if (l.file == nullptr || !family_->imageRecord(*l.file, styleFlags & 3, l.cp, record)) return false;
    *above = topOf(rds16(record + 6));
    *below = static_cast<int16_t>(record[1] - *above);
    return true;
  }
  int shape(const char* text, uint32_t len, uint8_t before, uint8_t after, const char* language, uint16_t sizePx, uint8_t styleFlags,
            freeink::book::ShapedGlyph* out, uint32_t cap) override {
    const SizeFile* f = fileOfWord(text, len, sizePx, styleFlags);
    return f != nullptr ? family_->shape(*f, family_->resolveStyle(*f, styleFlags & 3), text, len, before, after, language, out, cap) : -1;
  }
  const freeink::book::WordList* wordList(int script) override {
    // The layout asks for the words before it asks for a letter: the font brings the list.
    family_->letterFor(28, 0, freeink::book::letterKinds::probe(script));
    return family_->wordList(script);
  }
  uint16_t dropCapSize(int32_t capPx, uint16_t textPx, uint8_t styleFlags) override {
    const SizeFile* text = family_->pick(textPx);
    const SizeFile* best = nullptr;
    for (const auto& f : family_->files_) {  // from small to large
      if (f->member != 0 || (text != nullptr && f->px <= text->px)) continue;
      if (family_->ready(*f) && family_->capHeight(*f, styleFlags & 3) <= capPx + capPx / 24) best = f.get();
    }
    return best != nullptr ? static_cast<uint16_t>(best->px) : 0;
  }
  // The font of the script of a word: the same one that letterFor() gives for its glyphs.
  const SizeFile* fileOfWord(const char* text, uint32_t len, uint16_t sizePx, uint8_t styleFlags) {
    for (uint32_t i = 0; i < len;) {
      const uint32_t cp = freeink::book::letterKinds::decode(text, len, i);
      const int script = freeink::book::letterKinds::scriptOf(cp);
      if (script >= 0) return family_->letterFor(sizePx, styleFlags & 3, freeink::book::letterKinds::shapedFonts(script)).file;
    }
    return family_->pick(sizePx);
  }
  bool otherMetrics(uint32_t cp, uint16_t sizePx, uint8_t styleFlags, int16_t* above, int16_t* below) override {
    const SizeFile* f = family_->letterFor(sizePx, styleFlags & 3, cp).file;
    if (f == nullptr || f->member == 0) return false;
    const Style& s = f->styles[family_->resolveStyle(*f, styleFlags & 3)];
    *above = s.ascender;
    *below = static_cast<int16_t>(-s.descender);
    return true;
  }
  bool startsLigature(uint32_t codepoint) override {
    for (uint8_t s = 0; s < 4; ++s) {
      const SharedTables* t = family_->faceTables(s);
      if (t == nullptr || (t->ligatureLeft >> (codepoint & 31) & 1) != 0) return true;
    }
    return false;
  }
  void forgetStanding() {
    for (Asked& a : asked_) a = Asked{};
  }

 private:
  CpFamily* family_;
  // The last answers of stands(): a page asks for each bracket at each draw.
  struct Asked {
    uint32_t number = 0;
    uint16_t sizePx = 0;
    uint8_t style = 0;
    bool stands = false;
  };
  Asked asked_[16];
  uint32_t nextAsked_ = 0;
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
  // With little memory the store is smaller: a word is shaped again more often.
  static constexpr uint32_t kSets = 128, kGlyphsMost = 1024, kGlyphsLeast = 320;
  struct Kept {
    uint32_t hash[2] = {};
    uint32_t at = 0;  // counts on over the end of `glyphs`: old words are overwritten
    uint8_t count = 0;
  } kept[kSets][2];
  std::unique_ptr<freeink::book::ShapedGlyph[]> glyphs;
  uint32_t glyphRoom = 0;  // in `glyphs`
  uint32_t next = 0;
  bool init(bool small) {
    glyphRoom = small ? kGlyphsLeast : kGlyphsMost;
    next = glyphRoom;
    glyphs.reset(new (std::nothrow) freeink::book::ShapedGlyph[glyphRoom]);
    return glyphs != nullptr;
  }
  Kept* find(const uint32_t* hash) {
    for (Kept& k : kept[hash[0] % kSets]) {
      if (k.count > 0 && k.hash[0] == hash[0] && k.hash[1] == hash[1] && next - k.at <= glyphRoom) return &k;
    }
    return nullptr;
  }
  void keep(const uint32_t* hash, const freeink::book::ShapedGlyph* from, uint32_t n) {
    if (n == 0 || n > 64) return;
    if (next % glyphRoom + n > glyphRoom) next += glyphRoom - next % glyphRoom;
    Kept* set = kept[hash[0] % kSets];
    Kept& k = set[0].count == 0 || set[0].at < set[1].at ? set[0] : set[1];
    k = Kept{{hash[0], hash[1]}, next, static_cast<uint8_t>(n)};
    std::copy(from, from + n, glyphs.get() + next % glyphRoom);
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
  uint8_t member = 0;  // the font that brought it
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
bool CpFamily::addWords(std::unique_ptr<FontFileSource> file, uint8_t member) {
  uint8_t head[kWordsHead];
  if (file == nullptr || file->readAt(0, head, sizeof(head)) != static_cast<int32_t>(sizeof(head)) || memcmp(head, "XOWL", 4) != 0 || rd16(head + 4) != 1) {
    return false;
  }
  std::unique_ptr<Words, WordsDeleter> w(new (std::nothrow) Words());
  if (w == nullptr) return false;
  w->script = head[6];
  w->member = member;
  w->bytes = rd32(head + 8);
  w->list.longest = 0;
  const uint32_t parts = (w->bytes + kWordsPart - 1) / kWordsPart;
  if (!freeink::book::indicText::noSpaces(w->script) || w->script >= freeink::book::indicText::kScripts || w->bytes < 2 || (w->bytes & 1) != 0 ||
      parts > freeink::book::WordList::kMaxParts || parts != head[7] || file->size() != kWordsHead + w->bytes) {
    return false;
  }
  for (uint32_t k = 0; k < parts; ++k) w->keys[k] = rd32(head + 16 + 4 * k);
  if (member == 0) fingerprint_ = (fingerprint_ ^ w->bytes) * 16777619u;  // other line ends
  file->release();
  w->file = std::move(file);
  words_.push_back(std::move(w));
  return true;
}

CpFamily::Words* CpFamily::wordsOf(int script, int member) const {
  for (const auto& w : words_) {
    if (w->script == script && w->member == member) return w.get();
  }
  return nullptr;
}

const freeink::book::WordList* CpFamily::wordList(int script) {
  // Only the list of the font for this script. A font for another script can bring
  // one too, and then the line ends would depend on when that font was loaded.
  // The one of the reading font comes first.
  Words* w = wordsOf(script, 0);
  if (w == nullptr) {
    if (const int member = memberOf(script); member > 0) w = wordsOf(script, member);
  }
  if (w == nullptr) {
    if ((wordsAsked_ >> script & 1) == 0 && onWords) {
      wordsAsked_ |= 1u << script;
      if (auto file = onWords(script)) addWords(std::move(file), kShared);
    }
    w = wordsOf(script, kShared);
  }
  if (w != nullptr) {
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
  if (shaping_ == nullptr) {
    shaping_.reset(new (std::nothrow) Shaping());
    if (shaping_ != nullptr && !shaping_->init(memoryLeft_ != nullptr && memoryLeft_() < kMemoryForWords)) shaping_.reset();
  }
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
    std::copy_n(s.glyphs.get() + k->at % s.glyphRoom, k->count, out);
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
    if (!roomFor(3 * 1024)) return -1;  // the lists of a plan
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

CpFamily::CpFamily() { std::fill(std::begin(memberOf_), std::end(memberOf_), kNotAsked); }  // each cache is made on its first use
CpFamily::~CpFamily() {
  for (ClassTables* c : classTables_) delete c;
}

void CpFamily::setMaker(Maker maker) { makers_[adding_] = std::move(maker); }

// What the head of a file says about its styles.
static bool readStyles(FontFileSource& file, uint16_t* flags, CpFamily::Style* styles) {
  uint8_t head[32];
  if (file.readAt(0, head, 32) != 32 || memcmp(head, "CPFONT\0\0", 8) != 0 || rd16(head + 8) != 4) return false;
  *flags = rd16(head + 10);
  const uint8_t styleCount = head[12];
  for (uint8_t s = 0; s < styleCount && s < 4; ++s) {
    uint8_t t[32];
    if (file.readAt(32 + s * 32, t, 32) != 32) return false;
    const uint8_t id = t[0];
    if (id > 3) continue;
    CpFamily::Style& st = styles[id];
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
  return styles[0].present();
}

bool CpFamily::giveId(SizeFile& f) {
  if (f.id != kNoId) return true;
  for (uint32_t i = 0; i < kIds; ++i) {
    if (byId_[i] != nullptr) continue;
    byId_[i] = &f;
    f.id = static_cast<uint8_t>(i);
    return true;
  }
  return false;
}

bool CpFamily::ready(SizeFile& f) {
  if (f.file != nullptr) return true;
  if (!makers_[f.member] || (memoryLeft_ != nullptr && (memoryLeft_() < (f.member == 0 ? 4u : 8u) * 1024 || !pieceFor(1024))) || !giveId(f)) return false;
  std::unique_ptr<FontFileSource> file = makers_[f.member](f.pt);
  std::unique_ptr<Style[]> styles(new (std::nothrow) Style[4]);
  uint16_t flags = 0;
  if (file == nullptr || styles == nullptr || !readStyles(*file, &flags, styles.get())) return false;
  f.styles = std::move(styles);
  f.file = std::move(file);
  f.open = true;
  return true;
}

void CpFamily::idsOut(uint8_t* slots) const {
  std::fill(slots, slots + kIds, kNoId);
  for (size_t k = 0; k < files_.size(); ++k) {
    if (files_[k]->id != kNoId) slots[files_[k]->id] = static_cast<uint8_t>(k);
  }
}

bool CpFamily::idsIn(const uint8_t* slots) {
  for (uint32_t i = 0; i < kIds; ++i) {
    if (slots[i] == kNoId) continue;
    if (slots[i] >= files_.size()) return false;
    SizeFile* f = files_[slots[i]].get();
    if ((byId_[i] != nullptr && byId_[i] != f) || (f->id != kNoId && f->id != i)) return false;
  }
  for (uint32_t i = 0; i < kIds; ++i) {
    if (slots[i] == kNoId) continue;
    byId_[i] = files_[slots[i]].get();
    byId_[i]->id = static_cast<uint8_t>(i);
  }
  return true;
}

bool CpFamily::addFile(const std::string& name, std::unique_ptr<FontFileSource> file) {
  const bool made = static_cast<bool>(makers_[adding_]);
  if (file == nullptr || files_.size() >= (made ? 200u : 60u)) return false;
  auto f = std::make_unique<SizeFile>();
  f->styles.reset(new (std::nothrow) Style[4]);
  if (f->styles == nullptr || !readStyles(*file, &f->flags, f->styles.get())) return false;
  const size_t underscore = name.find_last_of('_');
  f->pt = static_cast<int16_t>(underscore == std::string::npos ? 0 : atoi(name.c_str() + underscore + 1));
  f->px = static_cast<int16_t>((f->pt * 150 + 36) / 72);
  f->member = adding_;
  if (f->member == 0) smallCaps_ = smallCaps_ && (f->flags & 0x0002) != 0;
  if (f->member == 0) {  // the backup fonts: kindsPrint()
    fingerprint_ = (fingerprint_ ^ file->size()) * 16777619u;
    fingerprint_ = (fingerprint_ ^ static_cast<uint32_t>(f->pt)) * 16777619u;
  }
  f->draws = file->drawsImages();
  f->bytes = file->picturesPrint();  // for the kept letters of the last page
  if (made) {  // ready() makes it again for the first text in this size
    f->styles.reset();
    f->open = false;
  } else {
    f->file = std::move(file);
  }
  files_.push_back(std::move(f));
  return true;
}

bool CpFamily::finish(std::string* error) {
  if (adding_ != 0) return true;  // endBackup() does it
  if (files_.empty()) {
    if (error != nullptr) *error = "no .cpfont v4 files";
    smallCaps_ = false;
    return false;
  }
  std::sort(files_.begin(), files_.end(), [](const auto& a, const auto& b) { return a->px < b->px; });
  for (auto& f : files_) {
    if (f->file) giveId(*f);
  }
  for (Picked& p : picked_) p = {};
  for (uint8_t s = 0; s < 4 && faces_.size() < 4; ++s) faces_.push_back(std::make_unique<Face>(this, s));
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

void CpFamily::addWordLists(const std::string& dir) {
  DIR* d = opendir(dir.c_str());
  while (dirent* e = d != nullptr ? readdir(d) : nullptr) {
    const std::string n = e->d_name;
    if (n.size() <= 6 || n.compare(n.size() - 6, 6, ".words") != 0) continue;
    if (FILE* fp = fopen((dir + "/" + n).c_str(), "rb")) addWords(std::make_unique<HostFontFile>(fp));
  }
  if (d != nullptr) closedir(d);
}

void CpFamily::useWordFolder(const std::string& dir) {
  const auto open = [dir](int script) { return fopen((dir + "/" + freeink::book::letterKinds::kNames[script] + ".words").c_str(), "rb"); };
  for (int script = 0; script < freeink::book::indicText::kScripts; ++script) {
    if (FILE* fp = open(script)) setWordsPrint(script, HostFontFile(fp).size() | 1u);
  }
  onWords = [open](int script) -> std::unique_ptr<FontFileSource> {
    FILE* fp = open(script);
    return fp != nullptr ? std::make_unique<HostFontFile>(fp) : nullptr;
  };
}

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
  addWordLists(dir);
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
    uint8_t record[16];
    kept = imageRecord(f, style, 'H', record) ? topOf(rds16(record + 6)) : 0;
  }
  return kept;
}

// The nearest file, but at most 10 % too large: a letter that is a little too
// small is less visible than one that is too large. None: the smallest file.
const CpFamily::SizeFile* CpFamily::pick(uint16_t sizePx, uint8_t member) const {
  // Asked for every character, with two sizes in turn (the text's and 28).
  for (const Picked& p : picked_) {
    if (p.sizePx == sizePx && p.member == member && p.file != nullptr) return p.file;
  }
  SizeFile* best = nullptr;
  for (const auto& f : files_) {
    if (f->member != member) continue;
    if (best != nullptr && f->px * 10 > sizePx * 11) continue;  // files_ is sorted: the first one is the smallest
    if (best == nullptr || std::abs(f->px - sizePx) <= std::abs(best->px - sizePx)) best = f.get();
  }
  if (best != nullptr && !const_cast<CpFamily*>(this)->ready(*best)) {
    // Short of memory: another size of this font that is there. Not for the caches:
    // the layout must come again (tablesMissing).
    const_cast<CpFamily*>(this)->tablesMissing_ = true;
    for (const auto& f : files_) {
      if (f->file && (f->member == member || (f->member == 0 && best->file == nullptr))) best = f.get();
    }
    return best->file ? best : nullptr;
  }
  picked_[nextPicked_] = {sizePx, member, best};
  nextPicked_ = static_cast<uint8_t>((nextPicked_ + 1) % 8);
  return best;
}

int CpFamily::pickedPx(uint16_t sizePx) const {
  const SizeFile* f = pick(sizePx);
  return f != nullptr ? f->px : 0;
}

bool CpFamily::hasSizePx(uint16_t sizePx) const {
  for (const auto& f : files_) {
    if (f->member == 0 && f->px == sizePx) return true;
  }
  return false;
}

bool CpFamily::roomForCharacters(uint32_t bytes) {
  constexpr size_t kLeave = 14 * 1024;  // for the rest of the layout
  while (memoryLeft_ != nullptr && (memoryLeft_() < bytes + kLeave || !pieceFor(bytes))) {
    const SharedTables* oldest = nullptr;
    for (const auto& t : shared_) {
      bool main = false;
      for (const SharedTables* m : faceTables_[0]) main = main || m == t.get();
      if (!main && (oldest == nullptr || t->lastUse < oldest->lastUse)) oldest = t.get();
    }
    if (oldest == nullptr) return memoryLeft_() > bytes + 2 * 1024 && pieceFor(bytes);
    for (auto& f : files_) {
      for (uint32_t k = 0; k < 4 && f->styles; ++k) {
        if (f->styles[k].tables == oldest) releaseTables(f->styles[k]);
      }
    }
  }
  return true;
}

bool CpFamily::roomFor(uint32_t bytes) {
  constexpr size_t kLeave = 3 * 1024;
  if (memoryLeft_ == nullptr || (memoryLeft_() >= bytes + kLeave && pieceFor(bytes))) return true;
  if (roomForCharacters(bytes)) return true;
  tablesMissing_ = true;
  return false;
}

void CpFamily::setMost(uint8_t most) {
  if (most == most_) return;
  most_ = most;
  std::vector<GlyphSlot>().swap(glyphCache_);
  lastKey_ = 0;
  if (fine_) fine_->forgetStanding();
  if (most < members_) rest(static_cast<uint8_t>(most + 1));
}

void CpFamily::rest(uint8_t from) {
  shaping_.reset();  // it has the tables of these files
  for (auto& f : files_) {  // ready() makes them again
    if (f->member < from || !f->file || !makers_[f->member]) continue;
    for (uint32_t k = 0; k < 4; ++k) {
      releaseTables(f->styles[k]);
      dropLayout(f->styles[k]);
    }
    f->styles.reset();
    f->file.reset();
    f->open = false;
  }
  for (Picked& p : picked_) p = {};
}

void CpFamily::forgetForms() {
  std::vector<GlyphSlot>().swap(glyphCache_);
  keptBuf_ = nullptr;
  lastKey_ = 0;
  if (fine_) fine_->forgetStanding();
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
    for (uint32_t k = 0; k < 4 && f->styles; ++k) {
      const Style& s = f->styles[k];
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
