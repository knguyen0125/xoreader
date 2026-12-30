#include "reader.h"

#if !defined(ARDUINO)
#include "host_ttf.h"
#endif

#include "epub/XmlSax.h"

#include <render/ImageRenderer.h>
#include <render/PageRenderer.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace xo {

using namespace freeink::book;
using freeink::font::StyleBold;
using freeink::font::StyleItalic;
using freeink::font::StyleNone;

namespace {


uint32_t fnv1a(const void* data, size_t len, uint32_t h = 2166136261u) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < len; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

// The X4 anti-aliasing levels: 2-bit coverage with CrossPoint's --darken-aa
// thresholds on 4-bit coverage (3, 6, 10), drawn as white, light gray, dark
// gray and black.
constexpr uint8_t kLevelGray[4] = {255, 196, 124, 17};
uint8_t level4(uint8_t gray) {
  const uint8_t cov4 = static_cast<uint8_t>((255 - gray) >> 4);
  return cov4 >= 10 ? 3 : cov4 >= 6 ? 2 : cov4 >= 3 ? 1 : 0;
}

}  // namespace

std::string userStylesheetText(const Options& o) {
  std::string css;
  const auto forced = [](const std::string& v) { return !v.empty() && v.back() == '!'; };
  const auto bare = [&](const std::string& v) { return forced(v) ? v.substr(0, v.size() - 1) : v; };
  const auto imp = [&](const std::string& v) { return forced(v) ? " !important" : ""; };
  const std::string align = bare(o.align);
  if (align == "justify" || align == "left") {
    css += forced(o.align) ? "body, p, li" : "body";
    css += " { text-align: " + (align == "left" ? std::string("start") : align) + imp(o.align) + "; }\n";
  }
  if (bare(o.indent) != "book") css += "p { text-indent: " + bare(o.indent) + "em" + imp(o.indent) + "; }\n";
  if (bare(o.paraSpace) != "book") {
    css += "p { margin-bottom: " + bare(o.paraSpace) + "em" + imp(o.paraSpace) + "; }\n";
  }
  // Line height: the book's CSS by default; a reader value overrides it
  // (user !important beats the book's rules, as in CSS).
  if (bare(o.lineHeight) != "book") {
    css += "body, p, li, dd, blockquote, div { line-height: " + bare(o.lineHeight) + " !important; }\n";
  }
  return css;
}


// The settings that are not in the user stylesheet.
void setTextOptions(const Options& o, LayoutParams* p) {
  p->embeddedStyles = o.bookStyle;
  p->focusReading = o.focusReading;
  p->vertical = static_cast<LayoutParams::Vertical>(o.vertical > 2 ? 0 : o.vertical);
  p->dropCaps = o.dropCaps;
  p->evenLines = o.evenLines;
  p->smallCaps = o.smallCaps;
  p->oldstyleFigures = o.oldstyleFigures;
  p->ligatures = o.ligatures;
  p->images = static_cast<LayoutParams::Images>(o.images < 3 ? o.images : 0);
  p->wordSpacingPct = o.wordSpacingPct;
  p->trackingPct = o.trackingPct;
  p->indentPct = o.indentPct;
  p->paragraphGapPct = o.paragraphGapPct;
}

void Reader::extractName(const ZipEntry& entry, char* out, size_t cap) const {
  // Keyed by the entry and the book file, not by the settings: a copy stays
  // valid when the reader changes the font size.
  uint32_t h = 2166136261u;
  const uint32_t parts[5] = {entry.nameHash, entry.localHeaderOffset, entry.compressedSize, entry.uncompressedSize,
                             static_cast<uint32_t>(src_->size())};
  for (uint32_t v : parts) h = (h ^ v) * 16777619u;
  snprintf(out, cap, "x_%08x.bin", static_cast<unsigned>(h));
}

bool Reader::isExtracted(const ZipEntry& entry) {
  for (const Extracted& e : extracted_) {
    if (e.offset == entry.localHeaderOffset) return e.ok;
  }
  char name[48];
  extractName(entry, name, sizeof(name));
  const bool ok = store_->fileSize(name) == static_cast<int64_t>(entry.uncompressedSize);
  extracted_.push_back({entry.localHeaderOffset, ok});
  return ok;
}

BookSource* Reader::redirectEntry(const ZipEntry& entry, void* user) {
  Reader* self = static_cast<Reader*>(user);
  if (self->extracting_ || self->store_ == nullptr || !self->isExtracted(entry)) return nullptr;
  char name[48];
  self->extractName(entry, name, sizeof(name));
  for (CacheFileSource& s : self->extractSources_) {
    if (s.name == name) return &s;
  }
  CacheFileSource& s = self->extractSources_[self->nextSource_];
  self->nextSource_ = static_cast<uint8_t>((self->nextSource_ + 1) % 8);
  s.store = self->store_;
  s.ahead = &self->ahead_;
  s.reader = self;
  if (self->ahead_.owner == &s) self->ahead_.owner = nullptr;
  s.name = name;
  s.bytes = entry.uncompressedSize;
  return &s;
}

// Inflates `entry` into its cache file, with the work block as scratch.
// The work block must be free (no layout or open page).
bool Reader::extractEntry(const ZipEntry& entry, ChapterScan* scan) {
  ahead_.owner = nullptr;
  char name[48];
  extractName(entry, name, sizeof(name));
  initLayoutArena();
  extracting_ = true;
  freeink::book::ZipEntryReader in;
  // Which step failed, for the log: 1 the entry in the book, 2 the new file,
  // 3 the memory, 4 a read or the unzip, 5 a write, 6 the size.
  uint8_t failed = in.open(*src_, entry, layoutArena_) != BookStatus::Ok ? 1 : !store_->beginWriteNew(name) ? 2 : 0;
  bool ok = failed == 0;
  if (ok) {
    constexpr uint32_t kChunk = 4096;
    uint8_t* buf = static_cast<uint8_t*>(layoutArena_.alloc(kChunk, 16));
    ok = buf != nullptr;
    if (!ok) failed = 3;
    uint32_t total = 0;
    while (ok) {
      const int32_t n = in.read(buf, kChunk);
      if (n < 0) ok = false, failed = 4;
      if (n <= 0) break;
      ok = store_->write(buf, static_cast<uint32_t>(n));
      if (!ok) failed = 5;
      if (scan != nullptr) scan->feed(reinterpret_cast<const char*>(buf), static_cast<uint32_t>(n));
      total += static_cast<uint32_t>(n);
    }
    ok = store_->endWrite() && ok && total == entry.uncompressedSize;
    if (!ok && failed == 0) failed = 6;
  }
  extracting_ = false;
  layoutArena_.reset();
  if (!ok) store_->remove(name);
  if (!ok && !interrupted_) stats_.unpackFailed = failed;
  for (Extracted& e : extracted_) {
    if (e.offset == entry.localHeaderOffset) e.ok = ok;
  }
  if (std::none_of(extracted_.begin(), extracted_.end(),
                   [&](const Extracted& e) { return e.offset == entry.localHeaderOffset; })) {
    extracted_.push_back({entry.localHeaderOffset, ok});
  }
  return ok;
}

namespace {
bool isJpeg(const ZipEntry& entry) {
  const char* dot = entry.name != nullptr ? strrchr(entry.name, '.') : nullptr;
  const auto is = [dot](const char* ending) {
    for (int k = 0;; ++k) {
      if ((dot[1 + k] | 0x20) != (ending[k] | 0x20)) return false;
      if (ending[k] == 0) return true;
    }
  };
  return dot != nullptr && (is("jpg") || is("jpeg"));
}
}  // namespace

// Extracts the chapter, then each compressed image it refers to, so that
// layout (and later drawing) reads them with no inflate state.
void Reader::extractChapterFiles(ChapterInfo& info, const char* href, const ZipEntry& entry) {
  constexpr uint8_t kDeflate = 8;
  // Only this chapter's files: a book can have more than 1,000 images.
  std::vector<Extracted>().swap(extracted_);
  // What the chapter contains: found while it is unzipped, else in one pass.
  ChapterScan scan;
  params_.chapterFlags = info.scanFlags;  // from an earlier, stopped layout
  if (entry.method == kDeflate && !isExtracted(entry)) {
    bool ok = extractEntry(entry, &scan);
    if (!ok && !interrupted_) {  // seen once on the X4, for one file of a book
      scan = ChapterScan();
      ok = extractEntry(entry, &scan);
    }
    if (ok) params_.chapterFlags = ChapterScan::kKnown | scan.flags;
    // The memory of a lean layout has no room for the unzip.
    if (!ok && options_.leanMemory) return;
  }
  initLayoutArena();
  // The XML parser of these two passes takes about 10 KB: from the lent
  // block, not from the heap, which can have little more at this moment.
  struct ScanPool {
    ScanPool(Arena& arena, bool inflated) {
      constexpr size_t kPool = 14 * 1024;
      if (!inflated) return;  // the inflater needs most of the block
      if (void* pool = arena.alloc(kPool, alignof(max_align_t))) XmlSax::setPool(pool, kPool);
    }
    ~ScanPool() { XmlSax::setPool(nullptr, 0); }
  };
  const bool inflated = entry.method != kDeflate || isExtracted(entry);
  if (params_.chapterFlags == 0) {
    {
      ScanPool pool(layoutArena_, inflated);
      params_.chapterFlags = ChapterLayout::scanChapter(*src_, entry, layoutArena_);
    }
    layoutArena_.reset();
  }
  if (!interrupted_) info.scanFlags = params_.chapterFlags;
  if ((params_.chapterFlags & ChapterScan::kImages) == 0) return;
  std::vector<uint32_t> hashes;
  {
    ScanPool pool(layoutArena_, inflated);
    ChapterLayout::collectImages(
        *src_, entry, href, layoutArena_,
        [](uint32_t hash, void* user) { static_cast<std::vector<uint32_t>*>(user)->push_back(hash); }, &hashes);
  }
  layoutArena_.reset();
  // JPEG files are read directly from the book: unpacking them to the card and
  // reading them again took more time than the decode of a small one. The
  // layout reads their sizes in a pass of its own, which knows 96 images.
  const bool direct = options_.leanMemory && hashes.size() < 96;
  for (uint32_t h : hashes) {
    const ZipEntry* image = book_.findByHash(h);
    if (image == nullptr || image->method != kDeflate || (direct && isJpeg(*image)) || isExtracted(*image)) continue;
    extractEntry(*image);
  }
}

#if !defined(ARDUINO)
bool Reader::open(const std::string& epubPath, const Options& options, std::string* error) {
  if (!hostSource_.open(epubPath)) {
    *error = "cannot open " + epubPath;
    return false;
  }
  // One cache folder for each book file.
  const uint32_t bookId = fnv1a(epubPath.data(), epubPath.size()) ^ static_cast<uint32_t>(hostSource_.size());
  char folder[32];
  snprintf(folder, sizeof(folder), "/book_%08x", bookId);
  if (!hostCache_.init(options.cacheDir + folder)) {
    *error = "cannot create cache folder " + options.cacheDir + folder;
    return false;
  }
  return openWith(hostSource_, hostCache_, options, error);
}
#endif

size_t Reader::workFront() const {
  const size_t keep = options_.keptGlyphStore;
  // In the lean set-up the front holds the page data only (at most about
  // 5 KB; a larger page takes the whole block, see beginPage).
  const size_t front = options_.leanMemory ? 6 * 1024 : 12 * 1024;
  return keep > 0 && keep + front <= layoutBuf_.size() ? layoutBuf_.size() - keep : layoutBuf_.size();
}

void Reader::initRenderArena(bool whole) {
  // `whole`: the kept glyphs are written over (layout buffers, images).
  if (whole && family_ != nullptr) family_->dropPageGlyphs();
  renderArena_.init(layoutBuf_.data(), whole ? layoutBuf_.size() : workFront());
}

void Reader::initLayoutArena() {
  if (layoutScratch_ != nullptr) {
    layoutArena_.init(layoutScratch_, layoutScratchSize_);
  } else {
    layoutArena_.init(layoutBuf_.data(), layoutBuf_.size());
  }
}

namespace {
// In place of the print of the fonts: pages with boxes, because the memory was too small
// for all fonts. They are good until the book opens again: then there is a new try.
constexpr uint32_t kFewFonts = 0xFE000000;
// Pages with letters of a backup font: only while that is still the same font.
BookStatus openCacheReader(PageCacheReader& r, CacheStorage& store, const char* name, uint32_t generation,
                           Arena& arena, bool lazy, const CpFamily* family, uint8_t mostFonts) {
  const BookStatus status = r.open(store, name, generation, arena, lazy);
  if (status != BookStatus::Ok || r.kinds() == 0 || family == nullptr) return status;
  const uint32_t print = mostFonts != CpFamily::kAllFonts ? kFewFonts + mostFonts : family->kindsPrint(r.kinds());
  if (print != r.kindsPrint()) return BookStatus::Stale;
  return status;
}
}  // namespace

bool Reader::reserveWorkBlock() {
  const size_t want = budget_.layout > budget_.render ? budget_.layout : budget_.render;
  if (layoutBuf_.size() == want) return true;
  std::vector<uint8_t>().swap(layoutBuf_);
  if (!fits(want)) return false;
  layoutBuf_.reserve(want);  // throws, or aborts without exceptions, when it does not fit
  layoutBuf_.assign(want, 0);
  return layoutBuf_.size() == want;
}

void Reader::addBookSheets(CssStylesheetBuilder& b, bool count) {
  for (size_t i = 0; i < book_.cssCount(); ++i) {
    const ZipEntry* entry = book_.cssEntry(i);
    if (entry == nullptr) continue;
    b.addSheet(*src_, *entry, layoutArena_);
    layoutArena_.reset();
    if (!count) ++cssSheets_;
  }
}

// Counts the book's stylesheet (sheetCount_) and returns the bytes its
// block needs, with room for the user stylesheet.
size_t Reader::countSheet() {
  // Extract compressed CSS files first: parsing one through the inflater
  // needs the 43 KB inflate state on top of the parse scratch.
  for (size_t i = 0; i < book_.cssCount(); ++i) {
    const ZipEntry* entry = book_.cssEntry(i);
    if (entry != nullptr && entry->method == 8 && !isExtracted(*entry)) extractEntry(*entry);
  }
  initLayoutArena();
  CssStylesheetBuilder counter;
  // 2 KB to know equal compounds; without it, their number is too high.
  constexpr uint32_t kSeen = 2048;
  std::unique_ptr<uint8_t[]> seen(new (std::nothrow) uint8_t[kSeen]);
  counter.beginCount(CssOrigin::Book, seen.get(), seen ? kSeen : 0);
  addBookSheets(counter, true);
  constexpr uint16_t kUserRules = 16, kUserCompounds = 32;
  SheetCount& c = sheetCount_;
  c.userBytes = kUserRules * sizeof(CssRule) + kUserCompounds * (sizeof(CssCompound) + sizeof(uint16_t)) +
                kUserRules * 24 + 96;  // CssStylesheetBuilder's default for the declarations
  c.rules = counter.ruleCount();
  c.refs = counter.refCount();
  // The count of different ones can be a little low (beginCount).
  c.compounds = std::min<uint32_t>(c.refs, counter.compoundCount() + (seen ? counter.compoundCount() / 16 + 8u : 0u));
  c.declBytes = counter.declBytes();
  c.bookBytes = c.rules * sizeof(CssRule) + c.compounds * sizeof(CssCompound) + c.refs * sizeof(uint16_t) + c.declBytes + 96;
  if (c.bookBytes + c.userBytes > budget_.sheet) {  // cap: keep the first rules that fit
    const double scale =
        static_cast<double>(budget_.sheet > c.userBytes ? budget_.sheet - c.userBytes : 0) / c.bookBytes;
    c.rules = static_cast<uint32_t>(c.rules * scale);
    c.compounds = static_cast<uint32_t>(c.compounds * scale);
    c.refs = static_cast<uint32_t>(c.refs * scale);
    c.declBytes = static_cast<uint32_t>(c.declBytes * scale);
    c.bookBytes = c.rules * sizeof(CssRule) + c.compounds * sizeof(CssCompound) + c.refs * sizeof(uint16_t) + c.declBytes + 96;
  }
  return c.bookBytes + c.userBytes;
}

bool Reader::openWith(BookSource& source, CacheStorage& cache, const Options& options, std::string* error) {
  options_ = options;
  guarded_.reader = this;
  guarded_.source = &source;
  src_ = &guarded_;
  store_ = &cache;
  extracted_.clear();
  freeink::book::ZipEntryReader::setRedirect(&Reader::redirectEntry, this);
  // Layout and render never run at the same time (a chapter is laid out
  // completely before its pages are read), so they share one block. It is
  // the largest block, so it is allocated first: on the X4 the heap has one
  // large free piece, and a smaller block taken from it first can leave too
  // little contiguous memory.
  if (!reserveWorkBlock()) {
    *error = "the work block does not fit";
    return false;
  }
  if (!options_.leanMemory && !indexBuf_.allocate(budget_.index)) {
    *error = "cannot allocate the index block";
    return false;
  }
  indexArena_.init(indexBuf_.data(), indexBuf_.size());
  sheetNeed_ = 0;
  sheetCount_ = SheetCount{};
  bookLoaded_ = false;
  if (!loadBook(error)) return false;
  initRenderArena(false);

  if (!loadFonts(error)) return false;

  params_.pageWidth = options_.pageWidth;
  params_.pageHeight = options_.pageHeight;
  params_.baseSizePx = options_.sizePx();
  if (options_.marginTop >= 0) params_.marginTop = options_.marginTop;
  if (options_.marginRight >= 0) params_.marginRight = options_.marginRight;
  if (options_.marginBottom >= 0) params_.marginBottom = options_.marginBottom;
  if (options_.marginLeft >= 0) params_.marginLeft = options_.marginLeft;
  params_.font = &fonts_;
  params_.stylesheet = options_.bookStyle ? &sheet_ : nullptr;
  setTextOptions(options_, &params_);
  params_.repeatTableHeader = options_.repeatTableHeader;
  // The built-in root alignment is left, as in browsers; the reader's
  // alignment comes from the user stylesheet.
  params_.defaultAlign = TextAlign::Start;
  params_.fine = family_->fine();
  language_ = book_.language()[0] != '\0' ? book_.language() : "en";
  params_.language = language_.c_str();
  family_->setLanguage(language_.c_str());
  if (options_.hyphenate) loadHyphenation();
  params_.hyphenator = hyphenator_.ready() ? &hyphenator_ : nullptr;

  generation_ = layoutGenerationHash(params_, fontPrint_);

  // One allocation at the final size: growing the list copies it into a
  // block 1.5-2 times larger.
  std::vector<ChapterInfo>().swap(chapters_);
  if (!fits(book_.spineCount() * sizeof(ChapterInfo))) {
    *error = "not enough memory for the chapter list (" + std::to_string(book_.spineCount()) + " chapters)";
    return false;
  }
  chapters_.resize(book_.spineCount());
  loadReadyFile();
  return true;
}

std::string Reader::cacheName(size_t index, bool second) const {
  char name[64];
  pageCacheName(static_cast<uint16_t>(index), generation_, name, sizeof(name));
  std::string s = name;
  if (second) s += 'b';
  return s;
}

namespace {
constexpr const char* kLayoutFontsFile = "fonts.bin";
constexpr const char* kPageGlyphsFile = "glyphs.bin";
// A new file costs about as much as this number of font reads.
constexpr uint32_t kSaveAfterReads = 48;
constexpr uint32_t kSaveAfterGlyphs = 24;
}  // namespace

void Reader::loadLayoutFonts() {
  family_->setMemoryLeft(memoryLeft_, largestPiece_);
  if (memoryBelow(100 * 1024)) family_->releaseFiles();
  family_->beginLayout();
  if (store_->exists(kLayoutFontsFile)) {
    family_->loadLayoutCaches([this](uint32_t at, void* dst, uint32_t len) {
      return store_->readAt(kLayoutFontsFile, at, dst, len) == static_cast<int32_t>(len);
    });
  }
}

void Reader::saveLayoutFonts() {
  if (build_ != nullptr) return;  // the page file is open for writing
  if (family_->newLayoutReads() < kSaveAfterReads || !store_->beginWrite(kLayoutFontsFile)) return;
  const bool ok = family_->saveLayoutCaches([this](const void* p, uint32_t len) { return store_->write(p, len); });
  if (!store_->endWrite() || !ok) store_->remove(kLayoutFontsFile);
}

void Reader::savePageGlyphs() {
  if (!options_.leanMemory || family_ == nullptr || pageOpen_ || build_ != nullptr || family_->newPageGlyphs() < kSaveAfterGlyphs ||
      !store_->beginWrite(kPageGlyphsFile)) {
    return;
  }
  const bool ok = family_->savePageGlyphs([this](const void* p, uint32_t len) { return store_->write(p, len); });
  if (!store_->endWrite() || !ok) store_->remove(kPageGlyphsFile);
}

void Reader::endLean() {
  releaseBook();
  endLayoutFonts();
}

void Reader::endLayoutFonts() {
  ahead_ = ReadAhead{};
  leanFonts_ = false;
  // After an interrupt the reader waits for a page: do not write the file.
  if (family_ != nullptr && family_->layoutCachesInUse() && !interrupted_) saveLayoutFonts();
  if (family_ != nullptr) family_->endLayout();
}

void Reader::releaseBook() {
  if (!bookLoaded_) return;
  bookLoaded_ = false;
  sheetReleased_ = false;
  book_.close();
  sheet_ = CssStylesheet{};
  userSheet_ = CssStylesheet{};
  sheetBuf_.release();
  indexBuf_.release();
  std::vector<Extracted>().swap(extracted_);
}

// Only when the stylesheet has a block of its own.
void Reader::releaseSheet() {
  if (!bookLoaded_ || sheetBuf_.size() == 0) return;
  sheet_ = CssStylesheet{};
  userSheet_ = CssStylesheet{};
  sheetBuf_.release();
  sheetReleased_ = true;
}

namespace {
constexpr const char* kSheetFile = "css.bin";
}

struct Reader::SheetFile {
  char magic[4];
  uint32_t revision;  // of the layout and the CSS parser
  uint32_t book;      // BookIndex::fingerprint
  uint32_t cap;       // budget_.sheet: a smaller one drops rules
  uint32_t sizes;     // of the records
  uint32_t contentHash;
  uint32_t rules, compounds, refs, declBytes, userBytes, sheets;
  uint32_t sum;       // of the data after this header
};

Reader::SheetFile Reader::sheetFile() const {
  SheetFile h{};
  memcpy(h.magic, "XOCS", 4);
  h.revision = freeink::book::layoutRevision();
  h.book = book_.fingerprint();
  h.cap = static_cast<uint32_t>(budget_.sheet);
  h.sizes = static_cast<uint32_t>(sizeof(CssRule) << 16 | sizeof(CssCompound));
  return h;
}

bool Reader::loadSheet() {
  const SheetFile want = sheetFile();
  SheetFile h;
  if (store_->readAt(kSheetFile, 0, &h, sizeof(h)) != static_cast<int32_t>(sizeof(h)) ||
      memcmp(&h, &want, offsetof(SheetFile, contentHash)) != 0 || h.rules > 0xFFFF || h.compounds > 0xFFFF || h.refs > 0xFFFF ||
      h.declBytes > 0xFFFF || h.userBytes > 0xFFFF) {
    return false;
  }
  const uint32_t ruleBytes = h.rules * sizeof(CssRule), compoundBytes = h.compounds * sizeof(CssCompound),
                 refBytes = h.refs * sizeof(uint16_t);
  if (store_->fileSize(kSheetFile) != static_cast<int64_t>(sizeof(h) + ruleBytes + compoundBytes + refBytes + h.declBytes)) return false;
  const size_t need = ruleBytes + compoundBytes + refBytes + h.declBytes + 96 + h.userBytes;
  if (!fits(need) || !sheetBuf_.allocate(need)) return false;
  sheetArena_.init(sheetBuf_.data(), sheetBuf_.size());
  auto* rules = sheetArena_.allocArray<CssRule>(h.rules + 1);
  auto* compounds = sheetArena_.allocArray<CssCompound>(h.compounds);
  auto* refs = sheetArena_.allocArray<uint16_t>(h.refs + 1);
  auto* decls = static_cast<uint8_t*>(sheetArena_.alloc(h.declBytes + 1, 1));
  uint32_t at = sizeof(h), sum = 2166136261u;
  const auto get = [&](void* p, uint32_t n) {
    if (p == nullptr || (n > 0 && store_->readAt(kSheetFile, at, p, n) != static_cast<int32_t>(n))) return false;
    at += n;
    sum = fnv1a(p, n, sum);
    return true;
  };
  if (!get(rules, ruleBytes) || (h.compounds > 0 && !get(compounds, compoundBytes)) || !get(refs, refBytes) ||
      !get(decls, h.declBytes) || sum != h.sum) {
    sheetBuf_.release();
    return false;
  }
  sheet_ = CssStylesheet{};
  sheet_.rules = rules;
  sheet_.ruleCount = static_cast<uint16_t>(h.rules);
  sheet_.compounds = compounds;
  sheet_.compoundCount = static_cast<uint16_t>(h.compounds);
  sheet_.refs = refs;
  sheet_.refCount = static_cast<uint16_t>(h.refs);
  sheet_.decls = decls;
  sheet_.declBytes = h.declBytes;
  sheet_.origin = CssOrigin::Book;
  sheet_.contentHash = h.contentHash;
  cssSheets_ = h.sheets;
  cssSkipped_ = 0;
  return true;
}

void Reader::saveSheet() {
  if (cssSkipped_ > 0 || interrupted_) return;  // a file could not be read: try again the next time
  SheetFile h = sheetFile();
  h.contentHash = sheet_.contentHash;
  h.rules = sheet_.ruleCount;
  h.compounds = sheet_.compoundCount;
  h.refs = sheet_.refCount;
  h.declBytes = sheet_.declBytes;
  h.userBytes = static_cast<uint32_t>(sheetCount_.userBytes);
  h.sheets = cssSheets_;
  const uint32_t ruleBytes = h.rules * sizeof(CssRule), compoundBytes = h.compounds * sizeof(CssCompound),
                 refBytes = h.refs * sizeof(uint16_t);
  h.sum = fnv1a(sheet_.decls, h.declBytes,
                fnv1a(sheet_.refs, refBytes, fnv1a(sheet_.compounds, compoundBytes, fnv1a(sheet_.rules, ruleBytes))));
  if (!store_->beginWrite(kSheetFile)) return;
  bool ok = store_->write(&h, sizeof(h));
  ok = ok && (ruleBytes == 0 || store_->write(sheet_.rules, ruleBytes));
  ok = ok && (compoundBytes == 0 || store_->write(sheet_.compounds, compoundBytes));
  ok = ok && (refBytes == 0 || store_->write(sheet_.refs, refBytes));
  ok = ok && (h.declBytes == 0 || store_->write(sheet_.decls, h.declBytes));
  if (!store_->endWrite() || !ok) store_->remove(kSheetFile);
}

bool Reader::loadBook(std::string* error, bool withSheet) {
  if (bookLoaded_ && (!sheetReleased_ || !withSheet)) return true;
  releaseBook();
  initLayoutArena();
  const BookStatus status = book_.open(*src_, *store_, layoutArena_, allocCheck_);
  layoutArena_.reset();
  bookBytes_ = book_.bytes();
  if (status != BookStatus::Ok) {
    book_.close();
    *error = std::string("book open: ") + bookStatusName(status);
    return false;
  }

  // Book stylesheet from every CSS item in the manifest, in two passes: the
  // first counts the rules and compound selectors (countSheet, only once
  // per book), the second stores them in a block of exactly that size
  // (capped by budget_.sheet).
  if (!loadSheet()) {
    cssSheets_ = 0;
    if (sheetCount_.bookBytes == 0) sheetNeed_ = countSheet();  // also when an earlier load came from css.bin
    if (!fits(sheetNeed_) || !sheetBuf_.allocate(sheetNeed_)) {
      book_.close();
      *error = "not enough memory for the stylesheet block (" + std::to_string(sheetNeed_) + " B)";
      return false;
    }
    sheetArena_.init(sheetBuf_.data(), sheetBuf_.size());
    const SheetCount& c = sheetCount_;
    CssStylesheetBuilder builder;
    builder.begin(sheetArena_, CssOrigin::Book, static_cast<uint16_t>(c.rules > 0 ? c.rules : 1),
                  static_cast<uint16_t>(c.compounds > 0 ? c.compounds : 1), c.declBytes > 0 ? c.declBytes : 1,
                  static_cast<uint16_t>(c.refs > 0 ? c.refs : 1));
    addBookSheets(builder, false);
    sheet_ = builder.finish();
    cssSkipped_ = builder.skippedSheets();
    saveSheet();
  }
  userCss_ = userStylesheetText(options_);
  if (!userCss_.empty()) {
    CssStylesheetBuilder userBuilder;
    constexpr uint16_t kUserRules = 16, kUserCompounds = 32;  // as in countSheet
    if (userBuilder.begin(sheetArena_, CssOrigin::User, kUserRules, kUserCompounds)) {
      userBuilder.addText(userCss_.data(), static_cast<uint32_t>(userCss_.size()));
      userSheet_ = userBuilder.finish();
      params_.userStylesheet = &userSheet_;
    }
  }
  bookLoaded_ = true;
  return true;
}

int Reader::measure(const std::string& text, uint16_t sizePx, uint8_t styleFlags) {
  const uint8_t style = styleFlags & (StyleBold | StyleItalic);
  int width = 0;
  uint32_t prev = 0;
  for (size_t i = 0; i < text.size();) {
    const auto* u = reinterpret_cast<const unsigned char*>(text.data() + i);
    uint32_t cp = u[0];
    size_t n = 1;
    if (u[0] >= 0xF0 && i + 3 < text.size()) {
      cp = (u[0] & 0x07u) << 18 | (u[1] & 0x3Fu) << 12 | (u[2] & 0x3Fu) << 6 | (u[3] & 0x3Fu);
      n = 4;
    } else if (u[0] >= 0xE0 && i + 2 < text.size()) {
      cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
      n = 3;
    } else if (u[0] >= 0xC0 && i + 1 < text.size()) {
      cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
      n = 2;
    }
    if (prev != 0) width += params_.fine->kerning16(prev, cp, sizePx, style);
    width += params_.fine->advance16(cp, sizePx, style);
    prev = cp;
    i += n;
  }
  return (width + 8) >> 4;  // 1/16 px
}

#if !defined(ARDUINO)
namespace {
// XO_BACKUP="khmer=DIR:chinese=DIR:other=DIR": the backup fonts. With "!" behind
// the name ("chinese!=DIR"), also for letters that the main font has.
void hostBackups(CpFamily& family, const std::string& cacheDir, int sizePt) {
  namespace kinds = freeink::book::letterKinds;
  const char* all = getenv("XO_BACKUP");
  if (all == nullptr) return;
  auto dirs = std::make_shared<std::vector<std::string>>(kinds::kKinds);
  std::string item;
  for (const char* c = all;; ++c) {
    if (*c != ':' && *c != '\0') {
      item += *c;
      continue;
    }
    const size_t is = item.find('=');
    for (int k = 0; is != std::string::npos && k < kinds::kKinds; ++k) {
      const std::string name = item.substr(0, is);
      if (name != kinds::kNames[k] && name != std::string(kinds::kNames[k]) + "!") continue;
      (*dirs)[static_cast<size_t>(k)] = item.substr(is + 1);
      family.setKindFont(k, static_cast<uint32_t>(std::hash<std::string>{}(item.substr(is + 1))) | 1u, name.back() == '!');
    }
    item.clear();
    if (*c == '\0') break;
  }
  family.onKind = [&family, cacheDir, sizePt, dirs](int kind) {
    const std::string dir = (*dirs)[static_cast<size_t>(kind)];
    if (dir.empty()) return CpFamily::KindFont::None;
    if (hostMemoryLeft != nullptr && hostMemoryLeft() < 16 * 1024) return CpFamily::KindFont::NoMemory;
    if (!family.beginBackup()) return CpFamily::KindFont::None;
    std::string error;
    const std::string cache = cacheDir + "/ttf-" + dir.substr(dir.find_last_of('/') + 1);
    const bool ok = loadTtfDir(family, dir, cache, sizePt, &error) || family.loadDir(dir, &error);
    uint32_t bits = 0;
    for (int k = 0; k < kinds::kKinds; ++k) bits |= (*dirs)[static_cast<size_t>(k)] == dir ? 1u << k : 0u;
    family.endBackup(ok ? bits : 0);
    if (!ok) fprintf(stderr, "backup font %s: %s\n", dir.c_str(), error.c_str());
    return ok ? CpFamily::KindFont::Added : CpFamily::KindFont::None;
  };
}
}  // namespace
#endif

bool Reader::loadFonts(std::string* error) {
  {
    if (family_ == nullptr) {
      if (externalFonts_ != nullptr) {
        family_ = externalFonts_;
      } else {
#if !defined(ARDUINO)
        cpfont_ = std::make_unique<CpFamily>();
        // A folder with TTF or OTF files is a family too (engine/ttf).
        std::string ttfError;
        if (!loadTtfDir(*cpfont_, options_.cpfontDir, options_.cacheDir + "/ttf", options_.sizePt, &ttfError) &&
            !cpfont_->loadDir(options_.cpfontDir, error)) {
          if (!ttfError.empty()) *error = ttfError;
          return false;
        }
        hostBackups(*cpfont_, options_.cacheDir, options_.sizePt);
        if (const char* words = getenv("XO_WORDS")) cpfont_->useWordFolder(words);
        family_ = cpfont_.get();
#else
        *error = "no font family";
        return false;
#endif
      }
      fonts_.add(family_->face(0), StyleNone);
      fonts_.add(family_->face(1), StyleBold);
      fonts_.add(family_->face(2), StyleItalic);
      fonts_.add(family_->face(3), static_cast<uint8_t>(StyleBold | StyleItalic));
    }
    if (!family_->hasSizePx(options_.sizePx())) {
      fprintf(stderr, "warning: no .cpfont file for %u pt (%u px); using the nearest size (%s)\n",
              options_.sizePt, options_.sizePx(), family_->describe().c_str());
    }
    fontDescription_ = "cpfont " + options_.cpfontDir + ": " + family_->describe();
    fontPrint_ = family_->fingerprint();
    return true;
  }
}

const ChapterInfo& Reader::findChapter(size_t index) {
  ChapterInfo& info = chapters_[index];
  if (info.buildChecked) return info;
  info.buildChecked = true;
  // A cache file from an earlier run (complete, or a partial build) is
  // reused, as on a device. Either of the two names may hold it.
  if (options_.leanMemory) indexArena_.init(indexSmall_, sizeof(indexSmall_));
  for (const bool second : {false, true}) {
    const std::string name = cacheName(index, second);
    PageCacheReader existing;
    indexArena_.reset();
    if (store_->exists(name.c_str()) &&
        openCacheReader(existing, *store_, name.c_str(), generation_, indexArena_, lazyIndex(), family_, chapters_[index].mostFonts) == BookStatus::Ok &&
        existing.pageCount() >= (info.laidOut ? info.pages : 0)) {
      info.secondFile = second;
      info.pages = existing.pageCount();
      info.partial = existing.isPartial();
      info.totalPages = info.pages;
      if (info.partial && existing.buildBytesConsumed() > 0) {
        const uint64_t all = static_cast<uint64_t>(info.pages) * existing.buildBytesTotal() / existing.buildBytesConsumed();
        if (all > info.pages) info.totalPages = static_cast<uint32_t>(all);
      }
      info.laidOut = true;
      if (!info.partial) break;
    }
  }
  if (info.laidOut && !info.partial && readyBit(index)) info.imagesReady = true;
  return info;
}

const ChapterInfo& Reader::buildToAnchor(size_t index, const char* id, uint32_t morePages) {
  wantAnchor_ = ZipCatalog::hashPath(id);
  wantMorePages_ = morePages;
  const ChapterInfo& info = buildChapter(index, UINT32_MAX, [] { return true; });
  wantAnchor_ = 0;
  return info;
}

void Reader::loadHyphenation() {
  uint32_t len = 0;
  const uint8_t* data = freeink::book::hyphenationFor(language_.c_str(), &len);
  hyphenator_.init(data, len);
}

const ChapterInfo& Reader::buildToChar(size_t index, uint32_t at, uint32_t morePages) {
  wantChar_ = at;
  wantMorePages_ = morePages;
  const ChapterInfo& info = buildChapter(index, UINT32_MAX, [] { return true; });
  wantChar_ = UINT32_MAX;
  return info;
}

Reader::Prepared Reader::prepareChapter(size_t index, const std::function<bool()>& stop, bool images) {
  ChapterInfo& info = chapters_[index];
  if (images ? prepared(index) : textPrepared(index)) return Prepared::Done;
  interrupt_ = stop;
  Prepared result = Prepared::Done;
  buildChapter(index, UINT32_MAX, {});
  if (interrupted_) {
    result = Prepared::Stopped;
  } else if (info.status != BookStatus::Ok) {
    // No second try here. Without pages (memory was low, for example) the
    // reader tries again when it opens the chapter.
    if (info.pages == 0) {
      info.laidOut = false;
      info.status = BookStatus::Ok;
    } else {
      info.imagesReady = true;
    }
    result = Prepared::Failed;
  } else if (images && !info.imagesReady) {
    result = prepareImages(index);
  }
  interrupt_ = nullptr;
  if (result == Prepared::Done && info.imagesReady) setReadyBit(index);
  return result;
}

namespace {
constexpr const char* kReadyFile = "ready.bin";  // the generation hash, the number of the backup fonts, then the bits
constexpr const char* kGenerationsFile = "gens.bin";
constexpr size_t kMaxGenerations = 32;
}

// The settings that the cache folder has pages of, the present ones first.
void Reader::loadGenerations() {
  generations_.clear();
  oldPagesAt_ = 0;
  const int64_t bytes = store_->fileSize(kGenerationsFile);
  if (bytes > 0 && bytes % 4 == 0 && bytes <= static_cast<int64_t>(kMaxGenerations * 4)) {
    generations_.resize(static_cast<size_t>(bytes) / 4);
    if (store_->readAt(kGenerationsFile, 0, generations_.data(), static_cast<uint32_t>(bytes)) != bytes) generations_.clear();
  }
  if (!generations_.empty() && generations_[0] == generation_) return;
  generations_.erase(std::remove(generations_.begin(), generations_.end(), generation_), generations_.end());
  if (generations_.size() >= kMaxGenerations) generations_.pop_back();  // its pages stay
  generations_.insert(generations_.begin(), generation_);
  saveGenerations();
}

void Reader::addGeneration(uint32_t generation) {
  if (generations_.size() >= kMaxGenerations ||
      std::find(generations_.begin(), generations_.end(), generation) != generations_.end()) {
    return;
  }
  generations_.push_back(generation);
  saveGenerations();
}

void Reader::saveGenerations() {
  if (!store_->beginWrite(kGenerationsFile)) return;
  const bool ok = store_->write(generations_.data(), static_cast<uint32_t>(generations_.size() * 4));
  if (!store_->endWrite() || !ok) store_->remove(kGenerationsFile);
}

bool Reader::removeOldPages(const std::function<bool()>& stop) {
  if (build_ != nullptr) return false;
  while (generations_.size() > 1) {
    for (; oldPagesAt_ < chapters_.size(); ++oldPagesAt_) {
      if (stop && stop()) return false;
      char name[40];
      if (!pageCacheName(static_cast<uint16_t>(oldPagesAt_), generations_.back(), name, sizeof(name) - 1)) continue;
      if (store_->exists(name)) store_->remove(name);
      strcat(name, "b");  // ChapterInfo::secondFile
      if (store_->exists(name)) store_->remove(name);
    }
    oldPagesAt_ = 0;
    generations_.pop_back();
    saveGenerations();
  }
  return true;
}

constexpr const char* kKindsFile = "kinds.bin";  // u32 the layout revision, u32 the kinds, then CpFamily::Asked

void Reader::addBookKinds(uint32_t kinds) {
  kinds |= family_->fontsWanted();
  kindsChanged_ = kindsChanged_ || (bookKinds_ | kinds) != bookKinds_ || family_->asked().count != keptAsked_;
  bookKinds_ |= kinds;
}

void Reader::saveBookKinds() {
  if (!kindsChanged_ || build_ != nullptr || !store_->beginWrite(kKindsFile)) return;
  const uint32_t head[2] = {freeink::book::layoutRevision(), bookKinds_};
  const bool ok = store_->write(head, sizeof(head)) && store_->write(&family_->asked(), sizeof(CpFamily::Asked));
  if (!store_->endWrite() || !ok) store_->remove(kKindsFile);
  kindsChanged_ = false;
  keptAsked_ = family_->asked().count;
}

void Reader::loadReadyFile() {
  loadGenerations();
  // The backup fonts that this book needs, while the most memory is free.
  bookKinds_ = 0;
  kindsChanged_ = false;
  CpFamily::Asked asked;
  uint32_t head[2] = {};
  if (store_->fileSize(kKindsFile) == static_cast<int64_t>(sizeof(head) + sizeof(asked)) &&
      store_->readAt(kKindsFile, 0, head, sizeof(head)) == static_cast<int32_t>(sizeof(head)) && head[0] == freeink::book::layoutRevision() &&
      store_->readAt(kKindsFile, sizeof(head), &asked, sizeof(asked)) == static_cast<int32_t>(sizeof(asked))) {
    bookKinds_ = head[1];
    family_->loadKinds(asked);
  }
  keptAsked_ = family_->asked().count;
  readyChanged_ = false;
  readyBits_.assign((chapters_.size() + 7) / 8, 0);
  uint32_t ready[2] = {};
  if (store_->fileSize(kReadyFile) != static_cast<int64_t>(sizeof(ready) + readyBits_.size()) ||
      store_->readAt(kReadyFile, 0, ready, sizeof(ready)) != static_cast<int32_t>(sizeof(ready))) {
    return;
  }
  const uint32_t generation = ready[0];
  if (generation != generation_) {  // other settings
    addGeneration(generation);
    return;
  }
  // Other backup fonts for this book: look at each page file again.
  if (ready[1] != family_->kindsPrint(bookKinds_)) return;
  const auto n = static_cast<uint32_t>(readyBits_.size());
  if (store_->readAt(kReadyFile, sizeof(ready), readyBits_.data(), n) != static_cast<int32_t>(n)) {
    readyBits_.assign(n, 0);
  }
}

void Reader::saveReadyFile() {
  if (!readyChanged_ || build_ != nullptr || !store_->beginWrite(kReadyFile)) return;
  const uint32_t head[2] = {generation_, family_->kindsPrint(bookKinds_)};
  const bool ok = store_->write(head, sizeof(head)) &&
                  store_->write(readyBits_.data(), static_cast<uint32_t>(readyBits_.size()));
  if (!store_->endWrite() || !ok) store_->remove(kReadyFile);
  readyChanged_ = false;
}

Reader::Prepared Reader::prepareImages(size_t index) {
  ChapterInfo& info = chapters_[index];
  Prepared result = Prepared::Done;
  for (uint32_t p = 0; p < info.pages && result == Prepared::Done; ++p) {
    if (pollInterrupt()) {
      result = Prepared::Stopped;
      break;
    }
    initRenderArena(true);  // a page's data can need the whole block
    Page page{};
    size_t mark = 0;
    if (!openPage(index, p, &page, &mark)) continue;
    for (uint16_t i = 0; i < page.imageCount; ++i) {
      const PageImage& image = page.images[i];
      if (image.href == nullptr || strncmp(image.href, "#xo:", 4) == 0 || imageLevelsReady(image)) continue;
      dropBuild();  // of another chapter: one file is written at a time
      std::string error;
      if (!loadBook(&error, false)) {
        result = Prepared::Failed;
        break;
      }
      // The decoder needs the memory of the layout's font tables (about
      // 30 KB); the next chapter loads them again from fonts.bin.
      if (leanFonts_) endLayoutFonts();
      if (memoryBelow(kDecodeMemory)) releaseSheet();
      guardReads_ = true;
      ensureImageLevels(image);
      guardReads_ = false;
      if (interrupted_) {
        result = Prepared::Stopped;
        break;
      }
    }
  }
  if (result != Prepared::Stopped) info.imagesReady = true;
  initRenderArena(false);
  if (options_.leanMemory && !preparing_ && build_ == nullptr) releaseBook();
  return result;
}

void Reader::endPrepare() {
  if (!preparing_) {
    if (!interrupted_) saveReadyFile();  // a chapter without images that the reader opened
    return;
  }
  preparing_ = false;
  if (options_.leanMemory && build_ == nullptr) endLean();
  if (!interrupted_) saveReadyFile();  // else the next time: the reader waits for a page
}

const ChapterInfo& Reader::layoutChapter(size_t index) { return buildChapter(index, UINT32_MAX, {}); }

// Everything of one chapter's layout that must outlive a pause.
struct Reader::Build {
  size_t index = 0;
  std::string href;       // the chapter's file, and its entry in the book
  ZipEntry entry;
  std::string target;     // the page file's name
  bool second = false;
  bool hasImages = false;
  bool paused = false;    // its memory is in the swap file
  bool shown = false;     // ChapterInfo::pages are its pages (in the open page file)
  PageCacheWriter writer;
  ChapterLayoutSession session;
  MemBlock ownBuffers;
  Arena ownArena;
  Arena indexArena;       // the writer's page index, in the work block
  size_t beforeBuffers = 0;
  size_t workUsed = 0;
  // Paused:
  Arena layoutArena;
  uint8_t* scratch = nullptr;
  size_t scratchSize = 0;
  uint32_t scratchUsed = 0;
  uint32_t kinds = 0;     // of letters so far (CpFamily::usedKinds)
  // The page file being written, for a page reader.
  struct Pages : public CacheStorage {
    CacheStorage* store = nullptr;
    uint32_t size = 0;
    bool exists(const char*) override { return true; }
    bool remove(const char*) override { return false; }
    int64_t fileSize(const char*) override { return size; }
    int32_t readAt(const char*, uint32_t offset, void* dst, uint32_t len) override {
      return store->readBackAt(offset, dst, len);
    }
    bool beginWrite(const char*) override { return false; }
    bool write(const void*, uint32_t) override { return false; }
    bool endWrite() override { return false; }
  } pages;
};

Reader::Reader() = default;
Reader::~Reader() {
  dropBuild();
  freeink::book::ZipEntryReader::setRedirect(nullptr, nullptr);
}

const ChapterInfo& Reader::buildChapter(size_t index, uint32_t untilPages, const std::function<bool()>& stop) {
  ChapterInfo& info = chapters_[index];
  stats_ = LayoutStats{};
  interrupted_ = false;
  buildingPages_ = 0;
  // Lean set-up: the book data goes when this call ends, on every path, but
  // not while more chapters follow or this one is paused.
  struct Release {
    Reader* reader;
    ~Release() {
      if (reader->options_.leanMemory && !reader->preparing_ && reader->build_ == nullptr) reader->endLean();
    }
  } release{this};
  if (info.laidOut && !info.partial) return info;
  if (!info.buildChecked) {
    findChapter(index);
    if (info.laidOut && (!info.partial || info.pages >= untilPages)) return info;
  }
  if (info.laidOut && info.partial && info.pages >= untilPages && stop && stop()) return info;
  if (build_ != nullptr && build_->index != index) dropBuild();
  if (build_ != nullptr) resumeBuild();
  for (;;) {
    family_->setMost(info.mostFonts);
    if (build_ == nullptr && memoryBelow(kRestMemory)) family_->rest();
    if (build_ != nullptr || startBuild(index)) runBuild(untilPages, stop);
    // Not enough memory for the fonts of all scripts: half of them, those that the book
    // asked for first, and at the end only the font of the text. A page with boxes is
    // better than none.
    if (info.status != BookStatus::OutOfMemory || interrupted_ || build_ != nullptr || family_->fontsWanted() != 0 ||
        family_->backups() == 0 || info.mostFonts == 0) {
      return info;
    }
    info.mostFonts = static_cast<uint8_t>(std::min<uint32_t>(info.mostFonts, family_->backups()) / 2);
    info.status = BookStatus::Ok;
    info.laidOut = info.partial = false;
    info.pages = info.totalPages = 0;
  }
}

bool Reader::startBuild(size_t index) {
  ChapterInfo& info = chapters_[index];
  const auto fail = [&info](BookStatus status) {
    info.status = status;
    info.laidOut = true;
    return false;
  };
  const auto tl = std::chrono::steady_clock::now();
  std::string loadError;
  if (!loadBook(&loadError)) return fail(BookStatus::OutOfMemory);
  if (pollInterrupt()) return false;
  if (options_.leanMemory && !leanFonts_) {
    savePageGlyphs();
    loadLayoutFonts();
    leanFonts_ = true;
    ahead_.data.reset(new (std::nothrow) uint8_t[ReadAhead::kSize]);  // without it: direct reads
    if (pollInterrupt()) return false;
  }
  stats_.loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tl).count();
  const ZipEntry* found = book_.spineEntry(index);
  if (found == nullptr) {
    info.partial = false;
    return fail(BookStatus::NotFound);
  }
  // Copies: the index keeps an entry for a few lookups only.
  std::string href = found->name;
  ZipEntry entry = *found;
  entry.name = href.c_str();
  const auto tx = std::chrono::steady_clock::now();
  guardReads_ = true;
  extractChapterFiles(info, href.c_str(), entry);
  guardReads_ = false;
  if (interrupted_) return false;
  stats_.extractMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tx).count();
  if (options_.leanMemory && entry.method == 8 && !isExtracted(entry)) return fail(BookStatus::IoError);

  family_->forgetTablesMissing();
  build_.reset(new (std::nothrow) Build());
  if (build_ == nullptr) return fail(BookStatus::OutOfMemory);
  Build& b = *build_;
  b.index = index;
  b.href = std::move(href);
  b.entry = entry;
  b.entry.name = b.href.c_str();
  b.hasImages = (params_.chapterFlags & ChapterScan::kImages) != 0;
  // Build into the name that does not hold the current pages, so they stay
  // readable until the new file is better.
  b.second = info.laidOut && !info.secondFile;
  b.target = cacheName(index, b.second);
  indexArena_.reset();
  initLayoutArena();  // also resets the high-water mark
  if (layoutScratch_ != nullptr) initRenderArena(true);  // also resets its high-water mark
  if (options_.leanMemory) {
    // The writer's page index: in the idle work block, else its own block.
    void* mem = renderArena_.alloc(budget_.index, alignof(max_align_t));
    if (mem == nullptr && fits(budget_.index) && indexBuf_.allocate(budget_.index)) mem = indexBuf_.data();
    b.indexArena.init(mem, mem != nullptr ? budget_.index : 0);
  }
  // The writer's page index: 2.5 KB fixed + 1 KB per 128 pages (an
  // 8 KB block holds 640; the writer moves the others into the page file).
  // Not in the layout scratch: the layout
  // releases its scratch to marks, which would free index chunks.
  if (!b.writer.begin(*store_, b.target.c_str(), generation_, options_.leanMemory ? b.indexArena : indexArena_)) {
    build_.reset();
    return fail(BookStatus::IoError);
  }
  b.writer.setMetrics(params_.fine);
  family_->setUsedKinds(0);
  // With layout scratch (CrossPoint's lent frame buffer) there are two set-ups:
  // - lean: the layout engine's fixed buffers (26.5 KB on the X4) are in the
  //   scratch too; the work block holds the page index and the XML parser.
  //   A chapter that needs more scratch gets a block of its own for them.
  // - else: the buffers are in the idle work block, then the XML parser.
  xmlPoolSize_ = 0;
  const size_t reserve = options_.leanMemory ? renderArena_.mark() : layoutBufferReserve();
  if (layoutScratch_ != nullptr && layoutBuf_.size() > reserve + 4096) {
    const size_t n = layoutBuf_.size() - reserve - 16;
    void* pool = renderArena_.alloc(n, alignof(max_align_t));
    if (pool != nullptr) {
      xmlPoolSize_ = n;
      freeink::book::XmlSax::setPool(pool, xmlPoolSize_);
      freeink::book::XmlSax::resetHeapPeak();
    }
  }
  b.beforeBuffers = renderArena_.mark();
  guardReads_ = true;  // the search for images reads the whole chapter
  BookStatus status = b.session.begin(*src_, &book_, *src_, b.entry, b.href.c_str(), params_, layoutArena_, b.writer,
                                      nullptr, nullptr,
                                      layoutScratch_ != nullptr && !options_.leanMemory ? &renderArena_ : nullptr);
  if (status == BookStatus::OutOfMemory && options_.leanMemory && fits(layoutBufferReserve()) &&
      b.ownBuffers.allocate(layoutBufferReserve())) {
    b.session.abort();
    initLayoutArena();
    b.ownArena.init(b.ownBuffers.data(), b.ownBuffers.size());
    status = b.session.begin(*src_, &book_, *src_, b.entry, b.href.c_str(), params_, layoutArena_, b.writer, nullptr,
                             nullptr, &b.ownArena);
  }
  guardReads_ = false;
  if (interrupted_ && status == BookStatus::Ok) status = BookStatus::IoError;
  b.workUsed = renderArena_.mark();
  if (status != BookStatus::Ok) {
    finishBuild(status, false);
    return false;
  }
  return true;
}

void Reader::runBuild(uint32_t untilPages, const std::function<bool()>& stop) {
  Build& b = *build_;
  const auto t0 = std::chrono::steady_clock::now();
  BookStatus status = BookStatus::Ok;
  bool stopped = false;
  while (status == BookStatus::Ok && !b.session.done()) {
    status = b.session.step(1, restBetween, this);
    if (family_->tablesMissing()) status = BookStatus::OutOfMemory;  // text without kerning: not kept
    if (memoryBelow(4 * 1024) || (largestPiece_ != nullptr && largestPiece_() < 1536)) status = BookStatus::OutOfMemory;  // a failed request stops the X4
    if (family_->fontsWanted() != 0) status = BookStatus::OutOfMemory;  // the host must make a font ready first
    if (status != BookStatus::Ok || b.session.done()) break;
    if (b.session.pagesEmitted() >= untilPages && stop && stop()) {
      stopped = true;
      break;
    }
    buildingPages_ = b.session.pagesEmitted();
    uint32_t at = 0;
    if (wantAnchor_ != 0 && b.writer.charForAnchor(wantAnchor_, &at)) {
      wantAnchor_ = 0;
      untilPages = b.session.pagesEmitted() + wantMorePages_;
    }
    if (wantChar_ != UINT32_MAX && buildingPages_ > 0 && b.writer.charStart(buildingPages_ - 1) > wantChar_) {
      wantChar_ = UINT32_MAX;
      untilPages = b.session.pagesEmitted() + wantMorePages_;
    }
    if (pollInterrupt()) {
      stopped = true;
      break;
    }
  }
  stats_.layoutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  stats_.layoutHighWater = layoutArena_.highWater();
  if (!(stopped && pauseBuild())) finishBuild(status, stopped);
}

void Reader::estimatePages(ChapterInfo& info) const {
  const ChapterLayoutSession& s = build_->session;
  const uint64_t all = s.bytesConsumed() > 0 ? info.pages * s.bytesTotal() / s.bytesConsumed() : info.pages;
  info.totalPages = all > info.pages ? static_cast<uint32_t>(all) : info.pages;
}

// The layout ends: done, stopped without a pause, or failed. Its memory is in place.
void Reader::finishBuild(BookStatus status, bool stopped) {
  Build& b = *build_;
  ChapterInfo& info = chapters_[b.index];
  const uint32_t built = b.session.pagesEmitted();
  b.kinds = family_->usedKinds();
  b.writer.setKinds(b.kinds, info.mostFonts != CpFamily::kAllFonts ? kFewFonts + info.mostFonts : family_->kindsPrint(b.kinds));
  addBookKinds(b.kinds);
  // While paused, info.pages can be the pages of this same build.
  const uint32_t before = info.laidOut && !b.shown ? info.pages : 0;
  bool saved = false;
  if (status == BookStatus::Ok && b.session.done()) {
    b.writer.setTotalChars(b.session.totalChars());
    saved = b.writer.finish();
    if (saved) {
      info.partial = false;
      if (!b.hasImages) {
        info.imagesReady = true;
        setReadyBit(b.index);  // also when the reader waited for this layout: nobody prepares it again
      }
    }
  } else if (status == BookStatus::Ok && stopped && built > before) {
    b.writer.setTotalChars(0);
    saved = b.writer.suspend(static_cast<uint32_t>(b.session.bytesConsumed()),
                             static_cast<uint32_t>(b.session.bytesTotal()));
    if (saved) info.partial = true;
  } else {
    store_->endWrite();  // not better than the pages we have: drop it
    store_->remove(b.target.c_str());
  }
  if (saved) {
    if (info.secondFile != b.second) store_->remove(cacheName(b.index, info.secondFile).c_str());
    info.secondFile = b.second;
    info.pages = built;
    info.totalPages = built;
    if (info.partial) estimatePages(info);
    info.laidOut = true;
  } else {
    if (b.shown) {  // the pages shown so far were in the file that is gone
      info.laidOut = false;
      info.partial = false;
      info.pages = 0;
    }
    if (!interrupted_ && (!info.laidOut || status != BookStatus::Ok)) {
      info.status = status == BookStatus::Ok ? BookStatus::IoError : status;
      info.laidOut = true;
    }
  }
  b.session.abort();
  if (layoutScratch_ != nullptr) {
    stats_.bufferHighWater = b.ownArena.highWater() + renderArena_.highWater() - b.beforeBuffers;
  }
  if (xmlPoolSize_ > 0) {
    stats_.xmlPoolPeak = freeink::book::XmlSax::poolPeak();
    stats_.xmlHeapPeak = freeink::book::XmlSax::heapPeak();
    freeink::book::XmlSax::setPool(nullptr, 0);
    xmlPoolSize_ = 0;
  }
  build_.reset();
  layoutArena_.reset();
  if (layoutScratch_ != nullptr) initRenderArena(false);
  saveBookKinds();
}

// The page file gets the end of a partial one and stays open; the layout's
// memory goes to the swap file. False: not possible, the memory is in place.
bool Reader::pauseBuild() {
  Build& b = *build_;
  if (!options_.leanMemory || layoutScratch_ == nullptr || b.ownBuffers.size() > 0 || indexBuf_.size() > 0 ||
      freeink::book::XmlSax::heapNow() > 0 || memoryBelow(kPauseMemory)) {
    return false;
  }
  ChapterInfo& info = chapters_[b.index];
  const uint32_t built = b.session.pagesEmitted();
  b.writer.setTotalChars(0);
  b.kinds = family_->usedKinds();
  b.writer.setKinds(b.kinds, info.mostFonts != CpFamily::kAllFonts ? kFewFonts + info.mostFonts : family_->kindsPrint(b.kinds));
  addBookKinds(b.kinds);
  const bool better = !info.laidOut || b.shown || built > info.pages;
  const auto workUsed = static_cast<uint32_t>(b.workUsed);
  b.scratchUsed = static_cast<uint32_t>(layoutArena_.mark());
  if (!b.writer.checkpoint(static_cast<uint32_t>(b.session.bytesConsumed()),
                           static_cast<uint32_t>(b.session.bytesTotal()), &b.pages.size)) {
    return false;
  }
  if (!store_->swapOut(0, layoutScratch_, b.scratchUsed) ||
      !store_->swapOut(b.scratchUsed, layoutBuf_.data(), workUsed)) {
    b.writer.resume();  // finishBuild writes the end of the file again
    return false;
  }
  b.session.park();
  if (family_ != nullptr) family_->pauseLayout();
  b.layoutArena = layoutArena_;
  b.scratch = layoutScratch_;
  b.scratchSize = layoutScratchSize_;
  b.pages.store = store_;
  b.paused = true;
  if (better && built > 0) {
    b.shown = true;
    info.laidOut = true;
    info.partial = true;
    info.pages = built;
    estimatePages(info);
  }
  layoutArena_.reset();
  initRenderArena(false);
#if !defined(ARDUINO)
  // The X4 draws its pages here: a use of this memory while paused must show.
  memset(b.scratch, 0xA5, b.scratchSize);
  memset(layoutBuf_.data(), 0xA5, layoutBuf_.size());
#endif
  return true;
}

// Brings the memory back and goes on. When that fails, the pages so far stay
// as a partial chapter and build_ is empty.
bool Reader::resumeBuild() {
  Build& b = *build_;
  if (!b.paused) return true;
  if (layoutScratch_ != b.scratch || layoutScratchSize_ != b.scratchSize) {
    dropBuild();
    return false;
  }
  if (!leanFonts_) {  // freed for an image decode
    loadLayoutFonts();
    leanFonts_ = true;
  }
  // Drawing pages opened font files and the drawing of letters: 3 to 5 KB for each TTF font.
  if (memoryBelow(kDecodeMemory)) family_->releaseFiles();
  ahead_.owner = nullptr;
  if (!ahead_.data) ahead_.data.reset(new (std::nothrow) uint8_t[ReadAhead::kSize]);
  initRenderArena(true);
  renderArena_.alloc(b.workUsed, 1);
  layoutArena_ = b.layoutArena;
  if (!store_->swapIn(0, b.scratch, b.scratchUsed) ||
      !store_->swapIn(b.scratchUsed, layoutBuf_.data(), static_cast<uint32_t>(b.workUsed))) {
    dropBuild();
    return false;
  }
  family_->setUsedKinds(b.kinds);  // pages were drawn meanwhile
  // The end of the file goes last: until here the file is a good partial one.
  if (!b.writer.resume()) {
    b.session.unpark();
    b.paused = false;
    finishBuild(BookStatus::IoError, false);
    return false;
  }
  b.session.unpark();
  b.paused = false;
  return true;
}

void Reader::dropBuild() {
  if (build_ == nullptr) return;
  Build& b = *build_;
  ChapterInfo& info = chapters_[b.index];
  b.session.abandon();
  freeink::book::XmlSax::setPool(nullptr, 0);
  xmlPoolSize_ = 0;
  if (store_->endWrite() && b.shown) {
    if (info.secondFile != b.second) store_->remove(cacheName(b.index, info.secondFile).c_str());
    info.secondFile = b.second;
  } else {
    store_->remove(b.target.c_str());
    if (b.shown) {
      info.laidOut = false;
      info.partial = false;
      info.pages = 0;
    }
  }
  build_.reset();
  layoutArena_.reset();
  initRenderArena(false);
  saveBookKinds();
}

void Reader::dropPaused() {
  if (build_ == nullptr) return;
  dropBuild();
  if (options_.leanMemory && !preparing_) endLean();
}

// The chapter's page file, or the one that a paused layout keeps open.
BookStatus Reader::openChapterFile(PageCacheReader& pages, size_t index) {
  if (options_.leanMemory) indexArena_.init(indexSmall_, sizeof(indexSmall_));
  indexArena_.reset();
  CacheStorage* store = store_;
  if (build_ != nullptr && build_->index == index && build_->paused && build_->shown) store = &build_->pages;
  return openCacheReader(pages, *store, cacheName(index, chapters_[index].secondFile).c_str(), generation_, indexArena_,
                         lazyIndex(), family_, chapters_[index].mostFonts);
}

bool Reader::openPage(size_t chapterIndex, uint32_t pageIndex, Page* page, size_t* mark) {
  if (build_ == nullptr || build_->paused) family_->setMost(panelRead_ ? panelMostFonts_ : chapters_[chapterIndex].mostFonts);
  if (panelRead_) {
    uint8_t small[64];
    Arena arena;
    arena.init(options_.leanMemory ? small : indexBuf_.data(), options_.leanMemory ? sizeof(small) : indexBuf_.size());
    PageCacheReader panel;
    if (panel.open(*store_, "panel.fibp", kPanelGeneration, arena, true) != BookStatus::Ok) return false;
    *mark = renderArena_.mark();
    return panel.readPage(pageIndex, renderArena_, page) == BookStatus::Ok;
  }
  // A partial chapter serves the pages built so far: no full layout here
  // (it ran before the refresh and undid the stepwise build).
  const ChapterInfo& info = chapters_[chapterIndex].laidOut && chapters_[chapterIndex].pages > pageIndex
                                ? chapters_[chapterIndex]
                                : buildChapter(chapterIndex, pageIndex + 1, [] { return true; });
  if (pageIndex >= info.pages) return false;
  PageCacheReader reader;
  if (openChapterFile(reader, chapterIndex) != BookStatus::Ok) return false;
  *mark = renderArena_.mark();
  return reader.readPage(pageIndex, renderArena_, page) == BookStatus::Ok;
}

int Reader::chapterIndexOf(const char* path) {
  const bool loaded = bookLoaded_;
  std::string error;
  int found = -1;
  if (loadBook(&error)) {
    found = book_.spineIndexOf(path);
  }
  if (!loaded && options_.leanMemory) releaseBook();
  return found;
}

std::string Reader::chapterHref(size_t index) {
  const bool loaded = bookLoaded_;
  std::string error, href;
  if (index < chapters_.size() && loadBook(&error)) {
    if (const ZipEntry* entry = book_.spineEntry(index)) href = entry->name;
  }
  if (!loaded && options_.leanMemory) releaseBook();
  return href;
}

int32_t Reader::pageForAnchor(size_t chapterIndex, const char* id) {
  if (chapterIndex >= chapters_.size() || pageOpen_) return -1;
  const ChapterInfo& info = chapters_[chapterIndex];
  if (!info.laidOut) return -1;
  PageCacheReader pages;
  if (openChapterFile(pages, chapterIndex) != BookStatus::Ok) return -2;
  uint32_t at = 0;
  if (!pages.charForAnchor(ZipCatalog::hashPath(id), &at)) return -1;
  return static_cast<int32_t>(pages.pageForChar(at));
}

uint32_t Reader::pageChar(size_t chapterIndex, uint32_t page) {
  PageCacheReader pages;
  if (chapterIndex >= chapters_.size() || pageOpen_ || page >= chapters_[chapterIndex].pages ||
      openChapterFile(pages, chapterIndex) != BookStatus::Ok) {
    return UINT32_MAX;
  }
  return pages.charStart(page);
}

int32_t Reader::pageForChar(size_t chapterIndex, uint32_t at, uint32_t hint) {
  if (chapterIndex >= chapters_.size() || pageOpen_) return -1;
  const ChapterInfo& info = chapters_[chapterIndex];
  if (!info.laidOut || info.pages == 0) return -1;
  PageCacheReader pages;
  if (openChapterFile(pages, chapterIndex) != BookStatus::Ok) return -1;
  // Of a part of the chapter, only a page before the last one is certain.
  if (info.partial && pages.charStart(info.pages - 1) <= at) return -1;
  const uint32_t page = pages.pageForChar(at);
  return static_cast<int32_t>(hint < page && pages.charStart(hint) == pages.charStart(page) ? hint : page);
}

bool Reader::forEachPage(size_t chapterIndex, const std::function<bool(const Page&)>& visit) {
  const ChapterInfo& info = layoutChapter(chapterIndex);
  for (uint32_t p = 0; p < info.pages; ++p) {
    Page page{};
    size_t mark = 0;
    if (!openPage(chapterIndex, p, &page, &mark)) return false;
    const bool more = visit(page);
    renderArena_.release(mark);
    if (!more) break;
  }
  return true;
}

BookStatus Reader::renderPageTo(size_t chapterIndex, uint32_t pageIndex, const FrameTarget& target) {
  if (!beginPage(chapterIndex, pageIndex)) return BookStatus::NotFound;
  const BookStatus status = drawOpenPage(target);
  endPage();
  return status;
}

void Reader::imageLevelsName(const PageImage& image, char* out, size_t cap) {
  const uint32_t h = fnv1a(image.href, strlen(image.href));
  snprintf(out, cap, "img3_%08x_%ux%u.lvl", static_cast<unsigned>(h), image.width, image.height);
}

namespace {
struct LevelWriter {
  CacheStorage* store;
  uint16_t width;
  uint16_t rowsDone;
  int16_t* err;
  uint8_t* packed;
  bool ok;
  // Rows for one write: a write costs the X4 about 1 ms, however short.
  static constexpr uint32_t kBlock = 4096;
  std::unique_ptr<uint8_t[]> block;  // without it, each row alone
  uint32_t used = 0;
  bool crossed = false;  // it is no picture, but the sign for one
  bool put(const uint8_t* row, uint32_t bytes) {
    if (!block || bytes > kBlock) return ok = ok && store->write(row, bytes);
    if (used + bytes > kBlock) flush();
    memcpy(block.get() + used, row, bytes);
    used += bytes;
    return ok;
  }
  void flush() {
    if (used > 0) ok = ok && store->write(block.get(), used);
    used = 0;
  }
  static bool onRow(void* user, uint16_t y, const uint8_t* gray, uint16_t width) {
    auto* self = static_cast<LevelWriter*>(user);
    if (y != self->rowsDone) return true;  // rows arrive in order; ignore repeats
    const uint16_t w = width < self->width ? width : self->width;
    ditherRowLevels4(gray, w, self->err, self->packed);
    const uint32_t bpr = (self->width + 3u) / 4u;
    ++self->rowsDone;
    return self->put(self->packed, bpr);
  }
};
}  // namespace

bool Reader::imageLevelsReady(const PageImage& image) {
  char name[48];
  imageLevelsName(image, name, sizeof(name));
  return store_->fileSize(name) == static_cast<int64_t>((image.width + 3u) / 4u) * image.height;
}

bool Reader::ensureImageLevels(const PageImage& image) {
  char name[48];
  imageLevelsName(image, name, sizeof(name));
  const uint32_t bpr = (image.width + 3u) / 4u;
  // The decode (a PNG needs about 45-55 KB) runs in the layout scratch when
  // there is one (CrossPoint's lent frame buffer), else in the work block.
  Arena scratchArena;
  if (layoutScratch_ != nullptr) scratchArena.init(layoutScratch_, layoutScratchSize_);
  Arena& arena = layoutScratch_ != nullptr ? scratchArena : renderArena_;
  const size_t mark = arena.mark();
  LevelWriter w{store_, image.width, 0,
                arena.allocArray<int16_t>(image.width + 2u), static_cast<uint8_t*>(arena.alloc(bpr, 1)), true, nullptr, 0};
  w.block.reset(new (std::nothrow) uint8_t[LevelWriter::kBlock]);
  // Its size tells that the file is complete (imageLevelsReady).
  if (w.err == nullptr || w.packed == nullptr || !store_->beginWriteNew(name)) {
    arena.release(mark);
    return false;
  }
  memset(w.err, 0, (image.width + 2u) * sizeof(int16_t));
  // (The book data was loaded before the arena was set up: see beginPage.)
  readFailed_ = false;
  BookStatus st = ImageRenderer::render(*src_, book_, image, arena, LevelWriter::onRow, &w);
#if !defined(ARDUINO)
  if (getenv("XO_IMAGE_TRACE") != nullptr) {
    fprintf(stderr, "[image] %s %ux%u: %s, %u rows, scratch %zu B, refused %zu B\n", image.href, image.width, image.height,
            bookStatusName(st), w.rowsDone, arena.highWater(), arena.failedAllocSize());
  }
#endif
  // A picture that cannot be shown leaves a sign: a frame with a cross. Of a
  // damaged one, the part that is there shows.
  // After a stop or a read error nothing stays: the next time can be better.
  const bool lasting = !readFailed_ && (st == BookStatus::Unsupported || st == BookStatus::ParseError);
  const uint32_t least = image.width < image.height ? image.width : image.height;
  while (lasting && least > 8 && w.ok && (w.rowsDone == 0 || w.crossed) && w.rowsDone < image.height) {
    w.crossed = true;
    const uint32_t y = w.rowsDone++, along = y * (image.width - 1u) / (image.height - 1u);
    const auto dark = [&](uint32_t x) { w.packed[x >> 2] = static_cast<uint8_t>(w.packed[x >> 2] | 2u << (6 - 2 * (x & 3))); };
    memset(w.packed, 0, bpr);
    if (y == 0 || y + 1u == image.height) {
      for (uint32_t x = 0; x < image.width; ++x) dark(x);
    }
    for (const uint32_t x : std::initializer_list<uint32_t>{0, image.width - 1u, along, image.width - 1u - along}) dark(x);
    w.put(w.packed, bpr);
  }
  // Rows the decoder did not deliver stay white.
  memset(w.packed, 0, bpr);
  while (w.ok && w.rowsDone < image.height) {
    w.put(w.packed, bpr);
    ++w.rowsDone;
  }
  w.flush();
  const bool ok = store_->endWrite() && w.ok && !readFailed_ && (st == BookStatus::Ok || lasting);
  arena.release(mark);
  if (!ok) store_->remove(name);
  if (st == BookStatus::OutOfMemory && layoutScratch_ != nullptr && !interrupted_) {
    // A progressive JPEG, which is read at many places at the same time, or no
    // room for the unzip and the decoder together: unpack the file first.
    const ZipEntry* entry = book_.find(image.href);
    if (entry != nullptr && entry->method == 8 && !isExtracted(*entry) && extractEntry(*entry)) return ensureImageLevels(image);
  }
  return ok;
}

void Reader::drawImageLevels(const PageImage& image, const FrameTarget& target) {
  char name[48];
  imageLevelsName(image, name, sizeof(name));
  const uint32_t bpr = (image.width + 3u) / 4u;
  uint8_t chunk[2048];
  const uint32_t rowsPerRead = bpr > 0 && bpr <= sizeof(chunk) ? sizeof(chunk) / bpr : 0;
  if (rowsPerRead == 0) return;
  for (uint32_t y = 0; y < image.height;) {
    const uint32_t rows = image.height - y < rowsPerRead ? image.height - y : rowsPerRead;
    if (store_->readAt(name, y * bpr, chunk, rows * bpr) != static_cast<int32_t>(rows * bpr)) return;
    for (uint32_t r = 0; r < rows; ++r) {
      PageRenderer::drawLevelsRow(target, image.x, static_cast<int32_t>(image.y + y + r), chunk + r * bpr, image.width);
    }
    y += rows;
  }
}

bool Reader::beginPage(size_t chapterIndex, uint32_t pageIndex, bool decode) {
  missingImages_.clear();
  if (pageOpen_) endPage();
  // With a kept glyph store, a page with images needs the whole block for
  // the decode: then the kept glyphs are dropped.
  if (options_.keptGlyphStore > 0) initRenderArena(false);
  bool opened = openPage(chapterIndex, pageIndex, &openPage_, &openMark_);
  bool wholeBlock = false;
  // A page larger than the front of the block gets a block of its own, so
  // the kept glyphs stay (without them, a page takes 0.5 s more on the X4). A
  // justified Chinese page has a run for each character: up to 20 KB. In the
  // whole block it had 8 KB for its letters, and took 1.3 s.
  for (size_t bytes = 2 * workFront(); !opened && bytes <= 4 * workFront(); bytes += workFront()) {
    if (workFront() >= layoutBuf_.size() || layoutScratch_ == nullptr || !fits(bytes) ||
        (bytes > 2 * workFront() && memoryBelow(bytes + kLargePageMemory)) || !pageBuf_.allocate(bytes)) {
      break;
    }
    renderArena_.init(pageBuf_.data(), pageBuf_.size());
    opened = openPage(chapterIndex, pageIndex, &openPage_, &openMark_);
    if (!opened) pageBuf_.release();
  }
  if (!opened && workFront() < layoutBuf_.size()) {
    // Larger still, or no memory: use the whole block, as a page without
    // kept glyphs.
    initRenderArena(true);
    wholeBlock = true;
    opened = openPage(chapterIndex, pageIndex, &openPage_, &openMark_);
  }
  if (!opened) return false;
  pageOpen_ = true;
#if !defined(ARDUINO)
  if (getenv("XO_PAGE_TRACE") != nullptr) {
    fprintf(stderr, "[page] data %zu B, in %s\n", renderArena_.mark() - openMark_,
            wholeBlock ? "the whole block" : pageBuf_.size() > 0 ? "its own block" : "the front");
  }
#endif
  if (options_.keptGlyphStore > 0 && !wholeBlock && layoutScratch_ == nullptr && openPageHasImages()) {
    // The decode needs the whole work block: drop the kept glyphs and keep
    // the page data already read (it sits at the start of the block).
    const size_t used = renderArena_.mark();
    initRenderArena(true);
    if (used > 0) renderArena_.alloc(used, 1);
  }
  // Decode each image once into its level file (the decode uses the free
  // part of the work block, released before the glyph store is set up).
  for (uint16_t i = 0; i < openPage_.imageCount; ++i) {
    const PageImage& image = openPage_.images[i];
    if (image.href == nullptr || strncmp(image.href, "#xo:", 4) == 0 || imageLevelsReady(image)) continue;
    if (!decode) {
      missingImages_.push_back(&image);
      continue;
    }
    dropPaused();  // one file is written at a time, and the decoder needs its memory
    std::string loadError;
    if (!loadBook(&loadError, false)) continue;
    if (memoryBelow(kDecodeMemory)) releaseSheet();
    ensureImageLevels(image);
  }
  if (options_.leanMemory && build_ == nullptr) releaseBook();
  drawList_ = DrawList{};
  const bool keep = options_.keptGlyphStore > 0 && !wholeBlock && workFront() < layoutBuf_.size() &&
                    (layoutScratch_ != nullptr || !openPageHasImages());
  if (family_ != nullptr && keep) {
    // One-pass drawing: no draw list; the glyph store at the end of the
    // work block keeps glyphs from earlier pages.
    constexpr size_t kWants = 256 * 16;  // requests for glyphs not kept; more are read one by one
    // The request list is short-lived: in the scratch when there is one.
    initLayoutArena();
    Arena& listArena = layoutScratch_ != nullptr ? layoutArena_ : renderArena_;
    auto* wants = static_cast<uint8_t*>(listArena.alloc(kWants, alignof(max_align_t)));
    if (options_.leanMemory && !family_->hasPageGlyphs() && store_->exists(kPageGlyphsFile)) {
      family_->loadPageGlyphs(layoutBuf_.data() + workFront(), layoutBuf_.size() - workFront(),
                              [this](uint32_t at, void* dst, uint32_t len) {
                                return store_->readAt(kPageGlyphsFile, at, dst, len) == static_cast<int32_t>(len);
                              });
    }
    family_->beginPageGlyphs(layoutBuf_.data() + workFront(), layoutBuf_.size() - workFront(), true, wants,
                             wants != nullptr ? kWants : 0);
    family_->prewarmPage(openPage_);
    if (decode && family_->lettersMissing() && build_ != nullptr && build_->paused) {
      // No memory for new letters: the waiting layout gives it up (its pages stay).
      const Arena page = renderArena_;  // the open page is in it
      dropPaused();
      renderArena_ = page;
      family_->prewarmPage(openPage_);
    }
    // Draw the packed images from the store: no unpacking.
    drawList_.packed = true;
    drawList_.user = family_;
    drawList_.resolve = [](const uint8_t* px, void* user) { return static_cast<CpFamily*>(user)->packedFor(px); };
    memcpy(drawList_.levelCoverage, CpFamily::levelCoverage(), 4);
  } else if (family_ != nullptr) {
    // The draw list (about 1,500 glyphs), then the page's glyph bitmaps in
    // the rest of the work block.
    // One entry per glyph the page can draw (at most one per UTF-8 byte),
    // plus one underline box per run: sized to the page, so the glyph store
    // keeps the rest of the block.
    uint32_t drawCap = openPage_.runCount;
    for (uint16_t r = 0; r < openPage_.runCount; ++r) drawCap += openPage_.runs[r].len;
    if (drawCap > 4096) drawCap = 4096;
    drawList_.items = renderArena_.allocArray<DrawItem>(drawCap);
    drawList_.cap = drawList_.items != nullptr ? static_cast<uint16_t>(drawCap) : 0;
    drawList_.user = family_;
    drawList_.resolve = [](const uint8_t* px, void* user) { return static_cast<CpFamily*>(user)->packedFor(px); };
    memcpy(drawList_.levelCoverage, CpFamily::levelCoverage(), 4);
    // The rest of the work block holds this page's glyph bitmaps.
    const size_t freeBytes = layoutBuf_.size() - renderArena_.mark();
    const size_t cap = freeBytes > 64 * 1024 ? 64 * 1024 : freeBytes;
    if (cap > 8 * 1024) {
      auto* store = static_cast<uint8_t*>(renderArena_.alloc(cap - 64, alignof(max_align_t)));
      family_->beginPageGlyphs(store, store != nullptr ? cap - 64 : 0);
      family_->prewarmPage(openPage_);
    }
  }
  return true;
}

bool Reader::openPageHasImages() const {
  if (!pageOpen_) return false;
  for (uint16_t i = 0; i < openPage_.imageCount; ++i) {
    const PageImage& image = openPage_.images[i];
    if (image.href != nullptr && strncmp(image.href, "#xo:", 4) != 0) return true;
  }
  return false;
}

BookStatus Reader::drawOpenPage(const FrameTarget& target, Parts parts) {
  if (!pageOpen_) return BookStatus::NotFound;
  if (parts != Parts::ImagesOnly) {
    if (drawList_.complete) {
      PageRenderer::replay(drawList_, target);
    } else {
      family_->packedMode_ = drawList_.packed;
      PageRenderer::renderText(openPage_, fonts_, target, nullptr, params_.fine,
                               drawList_.items != nullptr || drawList_.packed ? &drawList_ : nullptr);
      family_->packedMode_ = false;
    }
    PageRenderer::renderRules(openPage_, target);
  }
  if (parts != Parts::TextOnly) {
    // A B/W pass with AA off is the base of the images' gray refresh: draw
    // them with the AA base rule (every inked level black).
    FrameTarget imageTarget = target;
    if (imageTarget.format == FrameFormat::X4Sharp) imageTarget.format = FrameFormat::X4Bw;
    for (uint16_t i = 0; i < openPage_.imageCount; ++i) {
      const PageImage& image = openPage_.images[i];
      if (image.href != nullptr && strncmp(image.href, "#xo:", 4) != 0) drawImageLevels(image, imageTarget);
    }
  }
  return BookStatus::Ok;
}

void Reader::endPage() {
  if (!pageOpen_) return;
  if (family_ != nullptr) family_->endPageGlyphs();
  renderArena_.release(openMark_);
  if (pageBuf_.size() > 0) {
    initRenderArena(false);
    pageBuf_.release();
  }
  pageOpen_ = false;
  if (memoryBelow(CpFamily::kMemoryForDrawing)) family_->rest(), family_->releaseFiles();
}

#if !defined(ARDUINO)
bool Reader::renderPage(size_t chapterIndex, uint32_t pageIndex, Image* out) {
  const int w = options_.pageWidth;
  const int h = options_.pageHeight;
  out->width = w;
  out->height = h;
  out->gray.assign(static_cast<size_t>(w) * h, 255);
  std::vector<uint8_t> fb(static_cast<size_t>(w) * h, 255);
  FrameTarget target{fb.data(), static_cast<int16_t>(w), static_cast<int16_t>(h), static_cast<int16_t>(w),
                     FrameFormat::Gray8, FrameRotation::None};
  if (options_.antialias) {
    const BookStatus status = renderPageTo(chapterIndex, pageIndex, target);
    for (size_t i = 0; i < fb.size(); ++i) out->gray[i] = kLevelGray[level4(fb[i])];
    return status == BookStatus::Ok;
  }
  // As the X4 with AA off: text black and white (FrameFormat::X4Sharp, ink
  // at >= 50 % coverage), images still in 4 gray levels.
  // As the X4 shows a page with a large new image: the text first.
  if (options_.leanMemory && beginPage(chapterIndex, pageIndex, false)) {
    if (!missingImages_.empty()) {
      std::vector<uint8_t> early(fb);
      FrameTarget first = target;
      first.framebuffer = early.data();
      drawOpenPage(first, Parts::TextOnly);
    }
    endPage();
  }
  if (!beginPage(chapterIndex, pageIndex)) return false;
  BookStatus status = drawOpenPage(target, Parts::TextOnly);
  for (size_t i = 0; i < fb.size(); ++i) out->gray[i] = (255 - fb[i]) >> 4 >= 8 ? kLevelGray[3] : kLevelGray[0];
  FrameTarget images{out->gray.data(), static_cast<int16_t>(w), static_cast<int16_t>(h), static_cast<int16_t>(w),
                     FrameFormat::Gray8, FrameRotation::None};
  drawOpenPage(images, Parts::ImagesOnly);
  endPage();
  return status == BookStatus::Ok;
}
#endif

}  // namespace xo
