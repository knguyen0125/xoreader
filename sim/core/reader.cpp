#include "reader.h"

#if XO_ENGINE
#include "epub/XmlSax.h"
#endif

#include <render/ImageRenderer.h>
#include <render/PageRenderer.h>
#include <text/hyph_en_us.h>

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

#if !XO_ENGINE
bool readFile(const std::string& path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  fseek(f, 0, SEEK_END);
  const long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  out->resize(static_cast<size_t>(size));
  const bool ok = fread(out->data(), 1, out->size(), f) == out->size();
  fclose(f);
  return ok;
}
#endif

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
#if XO_ENGINE
  std::string css;
  const auto forced = [](const std::string& v) { return !v.empty() && v.back() == '!'; };
  const auto bare = [&](const std::string& v) { return forced(v) ? v.substr(0, v.size() - 1) : v; };
  const auto imp = [&](const std::string& v) { return forced(v) ? " !important" : ""; };
  const std::string align = bare(o.align);
  if (align == "justify" || align == "left") {
    css += forced(o.align) ? "body, p, li" : "body";
    css += " { text-align: " + align + imp(o.align) + "; }\n";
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
#else
  (void)o;
  return std::string();
#endif
}

Reader::Reader() = default;
#if XO_ENGINE
Reader::~Reader() { freeink::book::ZipEntryReader::setRedirect(nullptr, nullptr); }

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
  s.name = name;
  s.bytes = entry.uncompressedSize;
  return &s;
}

// Inflates `entry` into its cache file, with the work block as scratch.
// The work block must be free (no layout or open page).
bool Reader::extractEntry(const ZipEntry& entry) {
  char name[48];
  extractName(entry, name, sizeof(name));
  initLayoutArena();
  extracting_ = true;
  freeink::book::ZipEntryReader in;
  bool ok = in.open(*src_, entry, layoutArena_) == BookStatus::Ok && store_->beginWrite(name);
  if (ok) {
    constexpr uint32_t kChunk = 4096;
    uint8_t* buf = static_cast<uint8_t*>(layoutArena_.alloc(kChunk, 16));
    ok = buf != nullptr;
    uint32_t total = 0;
    while (ok) {
      const int32_t n = in.read(buf, kChunk);
      if (n < 0) ok = false;
      if (n <= 0) break;
      ok = store_->write(buf, static_cast<uint32_t>(n));
      total += static_cast<uint32_t>(n);
    }
    ok = store_->endWrite() && ok && total == entry.uncompressedSize;
  }
  extracting_ = false;
  layoutArena_.reset();
  if (!ok) store_->remove(name);
  for (Extracted& e : extracted_) {
    if (e.offset == entry.localHeaderOffset) e.ok = ok;
  }
  if (std::none_of(extracted_.begin(), extracted_.end(),
                   [&](const Extracted& e) { return e.offset == entry.localHeaderOffset; })) {
    extracted_.push_back({entry.localHeaderOffset, ok});
  }
  return ok;
}

// Extracts the chapter, then each compressed image it refers to, so that
// layout (and later drawing) reads them with no inflate state.
void Reader::extractChapterFiles(const ChapterInfo& info, const ZipEntry& entry) {
  constexpr uint8_t kDeflate = 8;
  if (entry.method == kDeflate && !isExtracted(entry)) extractEntry(entry);
  std::vector<uint32_t> hashes;
  initLayoutArena();
  ChapterLayout::collectImages(
      *src_, entry, info.href, layoutArena_,
      [](uint32_t hash, void* user) { static_cast<std::vector<uint32_t>*>(user)->push_back(hash); }, &hashes);
  layoutArena_.reset();
  for (uint32_t h : hashes) {
    const ZipEntry* image = book_.zip().findByHash(h);
    if (image != nullptr && image->method == kDeflate && !isExtracted(*image)) extractEntry(*image);
  }
}
#else
Reader::~Reader() = default;
#endif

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
  return keep > 0 && keep + 12 * 1024 <= layoutBuf_.size() ? layoutBuf_.size() - keep : layoutBuf_.size();
}

void Reader::initRenderArena(bool whole) {
  // `whole`: the kept glyphs are written over (layout buffers, images).
#if XO_ENGINE
  if (whole && family_ != nullptr) family_->dropPageGlyphs();
#endif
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
// The SDK's reader (baseline build) has no lazy mode.
BookStatus openCacheReader(PageCacheReader& r, CacheStorage& store, const char* name, uint32_t generation,
                           Arena& arena, bool lazy) {
#if XO_ENGINE
  return r.open(store, name, generation, arena, lazy);
#else
  (void)lazy;
  return r.open(store, name, generation, arena);
#endif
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

#if XO_ENGINE
void Reader::addBookSheets(CssStylesheetBuilder& b, bool count) {
  for (size_t m = 0; m < book_.manifestCount(); ++m) {
    const ManifestItem* item = book_.manifestItem(m);
    if (strcmp(item->mediaType, "text/css") != 0) continue;
    const ZipEntry* entry = book_.zip().find(item->href);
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
  for (size_t m = 0; m < book_.manifestCount(); ++m) {
    const ManifestItem* item = book_.manifestItem(m);
    if (strcmp(item->mediaType, "text/css") != 0) continue;
    const ZipEntry* entry = book_.zip().find(item->href);
    if (entry != nullptr && entry->method == 8 && !isExtracted(*entry)) extractEntry(*entry);
  }
  initLayoutArena();
  CssStylesheetBuilder counter;
  counter.beginCount();
  addBookSheets(counter, true);
  constexpr uint16_t kUserRules = 16, kUserCompounds = 32;
  SheetCount& c = sheetCount_;
  c.userBytes = kUserRules * sizeof(CssRule) + kUserCompounds * sizeof(CssCompound) +
                (kUserRules / 4 + 1) * sizeof(CssDecl) + 96;
  c.rules = counter.ruleCount();
  c.compounds = counter.compoundCount();
  c.importants = counter.importantCount();
  c.bookBytes = c.rules * sizeof(CssRule) + c.compounds * sizeof(CssCompound) + c.importants * sizeof(CssDecl) + 96;
  if (c.bookBytes + c.userBytes > budget_.sheet) {  // cap: keep the first rules that fit
    const double scale =
        static_cast<double>(budget_.sheet > c.userBytes ? budget_.sheet - c.userBytes : 0) / c.bookBytes;
    c.rules = static_cast<uint32_t>(c.rules * scale);
    c.compounds = static_cast<uint32_t>(c.compounds * scale);
    c.importants = static_cast<uint32_t>(c.importants * scale);
    c.bookBytes = c.rules * sizeof(CssRule) + c.compounds * sizeof(CssCompound) + c.importants * sizeof(CssDecl) + 96;
  }
  return c.bookBytes + c.userBytes;
}
#endif

bool Reader::openWith(BookSource& source, CacheStorage& cache, const Options& options, std::string* error) {
  options_ = options;
  src_ = &source;
  store_ = &cache;
#if XO_ENGINE
  extracted_.clear();
  freeink::book::ZipEntryReader::setRedirect(&Reader::redirectEntry, this);
#endif
  // Layout and render never run at the same time (a chapter is laid out
  // completely before its pages are read), so they share one block. It is
  // the largest block, so it is allocated first: on the X4 the heap has one
  // large free piece, and a smaller block taken from it first can leave too
  // little contiguous memory.
  if (!reserveWorkBlock()) {
    *error = "the work block does not fit";
    return false;
  }
  // budget_.book == 0 with layout scratch: size the book block to the
  // book. Open it once into the work block (idle while a book opens) to
  // measure, then again into a block of that size. Most books need 4-10 KB
  // of the usual 32 KB. The stylesheet then gets its own block of its size.
  size_t bookSize = budget_.book;
  size_t sheetNeed = 0;
  initLayoutArena();
  if (bookSize == 0) {
    if (layoutScratch_ == nullptr) {
      bookSize = 32 * 1024;
    } else {
      bookArena_.init(layoutBuf_.data(), layoutBuf_.size());
      const BookStatus probe = book_.open(*src_, bookArena_, layoutArena_);
      layoutArena_.reset();
      if (probe != BookStatus::Ok) {
        *error = std::string("book open: ") + bookStatusName(probe);
        return false;
      }
      bookSize = bookArena_.mark() + 512;  // alignment may differ in the new block
#if XO_ENGINE
      // Count the stylesheet with this copy of the book too, so that the
      // larger of the two blocks is allocated first (a fragmented heap may
      // hold only one large free piece).
      sheetNeed = countSheet();
#endif
    }
  }
  std::vector<uint8_t>().swap(sheetBuf_);
#if XO_ENGINE
  if (sheetNeed > bookSize) {
    if (!fits(sheetNeed)) {
      *error = "not enough memory for the stylesheet block (" + std::to_string(sheetNeed) + " B)";
      return false;
    }
    sheetBuf_.assign(sheetNeed, 0);
  }
#endif
  if (!fits(bookSize) || !fits(budget_.index)) {
    *error = "not enough memory for the book block (" + std::to_string(bookSize) + " B)";
    return false;
  }
  bookBuf_.assign(bookSize, 0);
  indexBuf_.assign(budget_.index, 0);
  bookArena_.init(bookBuf_.data(), bookBuf_.size());
  initRenderArena(false);
  indexArena_.init(indexBuf_.data(), indexBuf_.size());

  if (bookBuf_.size() != bookSize || layoutBuf_.empty() ||
      indexBuf_.size() != budget_.index) {
    *error = "cannot allocate the memory blocks";
    return false;
  }
  const BookStatus status = book_.open(*src_, bookArena_, layoutArena_);
  layoutArena_.reset();
  if (status != BookStatus::Ok) {
    *error = std::string("book open: ") + bookStatusName(status);
    return false;
  }

#if XO_ENGINE
  // Book stylesheet from every CSS item in the manifest, in two passes: the
  // first counts the rules and compound selectors (countSheet), the second
  // stores them in a block of exactly that size (capped by budget_.sheet).
  if (sheetNeed == 0) countSheet();
  const uint32_t rules = sheetCount_.rules, compounds = sheetCount_.compounds, importants = sheetCount_.importants;
  const size_t bookBytes = sheetCount_.bookBytes, userBytes = sheetCount_.userBytes;
  // The sheet goes into the free part of the book block when it fits (one
  // block less to place in a fragmented heap); else into its own block.
  {
    const size_t need = bookBytes + userBytes;
    void* inBook = sheetBuf_.size() >= need ? nullptr : bookArena_.alloc(need, alignof(max_align_t));
    if (inBook != nullptr) {
      std::vector<uint8_t>().swap(sheetBuf_);
      sheetInBook_ = need;
      sheetArena_.init(inBook, need);
    } else {
      if (sheetBuf_.size() < need) {
        std::vector<uint8_t>().swap(sheetBuf_);
        if (!fits(need)) {
          *error = "not enough memory for the stylesheet block (" + std::to_string(need) + " B)";
          return false;
        }
        sheetBuf_.assign(need, 0);
      }
      sheetInBook_ = 0;
      sheetArena_.init(sheetBuf_.data(), sheetBuf_.size());
    }
  }
  CssStylesheetBuilder builder;
  builder.begin(sheetArena_, CssOrigin::Book, static_cast<uint16_t>(rules > 0 ? rules : 1),
                static_cast<uint16_t>(compounds > 0 ? compounds : 1), static_cast<uint16_t>(importants));
  addBookSheets(builder, false);
  sheet_ = builder.finish();
#else
  // Baseline engine: one pass into a fixed block.
  sheetBuf_.assign(budget_.sheet, 0);
  sheetArena_.init(sheetBuf_.data(), sheetBuf_.size());
  CssStylesheetBuilder builder;
  builder.begin(sheetArena_);
  for (size_t m = 0; m < book_.manifestCount(); ++m) {
    const ManifestItem* item = book_.manifestItem(m);
    if (strcmp(item->mediaType, "text/css") != 0) continue;
    const ZipEntry* entry = book_.zip().find(item->href);
    if (entry == nullptr) continue;
    builder.addSheet(*src_, *entry, layoutArena_);
    layoutArena_.reset();
    ++cssSheets_;
  }
  sheet_ = builder.finish();
#endif
  cssSkipped_ = builder.skippedSheets();

  if (!loadFonts(error)) return false;
  if (options_.hyphenate) hyphenator_.init(k_hyph_en_us, k_hyph_en_us_size);

  params_.pageWidth = options_.pageWidth;
  params_.pageHeight = options_.pageHeight;
  params_.baseSizePx = options_.sizePx();
  if (options_.marginTop >= 0) params_.marginTop = options_.marginTop;
  if (options_.marginRight >= 0) params_.marginRight = options_.marginRight;
  if (options_.marginBottom >= 0) params_.marginBottom = options_.marginBottom;
  if (options_.marginLeft >= 0) params_.marginLeft = options_.marginLeft;
  params_.font = &fonts_;
  params_.stylesheet = &sheet_;
#if XO_ENGINE
  params_.repeatTableHeader = options_.repeatTableHeader;
#endif
#if XO_ENGINE
  // The built-in root alignment is left, as in browsers; the reader's
  // alignment comes from the user stylesheet.
  params_.defaultAlign = TextAlign::Left;
  params_.fine = family_->fine();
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
#else
  params_.defaultAlign = options_.justify ? TextAlign::Justify : TextAlign::Left;
#endif
  params_.language = book_.metadata().language[0] != '\0' ? book_.metadata().language : "en";
  if (hyphenator_.ready()) params_.hyphenator = &hyphenator_;

  uint32_t fontPrint = fontPrint_;
  for (const auto& face : faces_) fontPrint = fnv1a(face->data.data(), 4096, fontPrint ^ face->data.size());
  generation_ = layoutGenerationHash(params_, fontPrint);

  // One allocation at the final size: growing the list copies it into a
  // block 1.5-2 times larger (Book N: 65 chapters, about 230 B each with
  // their strings on the X4).
  std::vector<ChapterInfo>().swap(chapters_);
  if (!fits(book_.spineCount() * sizeof(ChapterInfo))) {
    *error = "not enough memory for the chapter list (" + std::to_string(book_.spineCount()) + " chapters)";
    return false;
  }
  chapters_.reserve(book_.spineCount());
  for (size_t s = 0; s < book_.spineCount(); ++s) {
    ChapterInfo info;
    info.href = book_.spineItem(s)->href;
    char name[64];
    pageCacheName(static_cast<uint16_t>(s), generation_, name, sizeof(name));
    info.cacheName = name;
    info.baseName = name;
    chapters_.push_back(info);
  }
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
#if XO_ENGINE
    if (prev != 0) width += params_.fine->kerning16(prev, cp, sizePx, style);
    width += params_.fine->advance16(cp, sizePx, style);
#else
    if (prev != 0) width += fonts_.kerning(prev, cp, sizePx, style) * 16;
    width += fonts_.advance(cp, sizePx, style) * 16;
#endif
    prev = cp;
    i += n;
  }
  return (width + 8) >> 4;  // 1/16 px
}

bool Reader::loadFonts(std::string* error) {
#if XO_ENGINE
  {
    if (family_ == nullptr) {
      if (externalFonts_ != nullptr) {
        family_ = externalFonts_;
      } else {
#if !defined(ARDUINO)
        cpfont_ = std::make_unique<CpFamily>();
        if (!cpfont_->loadDir(options_.cpfontDir, error)) return false;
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
#else
  fontDescription_ = "ttf " + options_.fontDir;
  const struct {
    const char* file;
    uint8_t style;
  } files[] = {
      {"Bitter-Medium.ttf", StyleNone},
      {"Bitter-Bold.ttf", StyleBold},
      {"Bitter-MediumItalic.ttf", StyleItalic},
      {"Bitter-BoldItalic.ttf", static_cast<uint8_t>(StyleBold | StyleItalic)},
  };
  for (const auto& f : files) {
    auto face = std::make_unique<Face>();
    const std::string path = options_.fontDir + "/" + f.file;
    if (!readFile(path, &face->data)) {
      *error = "cannot read font " + path;
      return false;
    }
    face->arenaBuf.assign(budget_.glyph, 0);
    face->arena.init(face->arenaBuf.data(), face->arenaBuf.size());
    face->font.setEmSizing(true);  // sizePx is the em, as CSS font-size
    if (!face->font.init(face->data.data(), static_cast<uint32_t>(face->data.size()), face->arena)) {
      *error = "cannot parse font " + path;
      return false;
    }
    fonts_.add(&face->font, f.style);
    faces_.push_back(std::move(face));
  }
  return true;
#endif
}

const ChapterInfo& Reader::layoutChapter(size_t index) { return buildChapter(index, UINT32_MAX, {}); }

const ChapterInfo& Reader::buildChapter(size_t index, uint32_t untilPages, const std::function<bool()>& stop) {
  ChapterInfo& info = chapters_[index];
  if (info.laidOut && !info.partial) return info;

  // First call: a cache file from an earlier run (complete, or a partial
  // build) is reused, as on a device. Either of the two names may hold it.
  if (!info.buildChecked) {
    info.buildChecked = true;
    const std::string base = info.baseName.c_str();
    for (const std::string& name : {base, base + "b"}) {
      PageCacheReader existing;
      indexArena_.reset();
      if (store_->exists(name.c_str()) &&
          openCacheReader(existing, *store_, name.c_str(), generation_, indexArena_, lazyIndex()) == BookStatus::Ok &&
          existing.pageCount() >= (info.laidOut ? info.pages : 0)) {
        info.cacheName = name;
        info.pages = existing.pageCount();
        info.partial = existing.isPartial();
        info.laidOut = true;
        if (!info.partial) break;
      }
    }
    if (info.laidOut && (!info.partial || info.pages >= untilPages)) return info;
  }
  if (info.laidOut && info.partial && info.pages >= untilPages && stop && stop()) return info;

  const ZipEntry* entry = book_.zip().find(info.href);
  if (entry == nullptr) {
    info.status = BookStatus::NotFound;
    info.laidOut = true;
    info.partial = false;
    return info;
  }
#if XO_ENGINE
  const auto tx = std::chrono::steady_clock::now();
  extractChapterFiles(info, *entry);
  info.extractMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tx).count();
#endif
  // Build into the name that does not hold the current pages, so they stay
  // readable until the new file is better.
  const std::string base = info.baseName.c_str();
  const std::string target = info.laidOut && info.cacheName == info.baseName ? base + "b" : base;
  indexArena_.reset();
  initLayoutArena();  // also resets the high-water mark
  PageCacheWriter writer;
  // The writer's page index: 1.5 KB of anchors + 1 KB per 128 pages (an
  // 8 KB block holds 768 pages). Not in the layout scratch: the layout
  // releases its scratch to marks, which would free index chunks.
  if (!writer.begin(*store_, target.c_str(), generation_, indexArena_)) {
    info.status = BookStatus::IoError;
    info.laidOut = true;
    return info;
  }
  const auto t0 = std::chrono::steady_clock::now();
  ChapterLayoutSession session;
  // With layout scratch (CrossPoint's lent frame buffer), the idle work
  // block holds the layout engine's fixed buffers: the scratch keeps room
  // for a chapter <style> sheet and the parser.
#if XO_ENGINE
  if (layoutScratch_ != nullptr) initRenderArena(true);  // also resets its high-water mark
  // The XML parser's memory: the part of the work block that the layout
  // buffers do not use (they need about 26.5 KB on the X4), else the heap.
  xmlPoolSize_ = 0;
  if (layoutScratch_ != nullptr && layoutBuf_.size() > kLayoutBufferReserve + 4096) {
    void* pool = renderArena_.alloc(layoutBuf_.size() - kLayoutBufferReserve, alignof(max_align_t));
    if (pool != nullptr) {
      xmlPoolSize_ = layoutBuf_.size() - kLayoutBufferReserve;
      freeink::book::XmlSax::setPool(pool, xmlPoolSize_);
      freeink::book::XmlSax::resetHeapPeak();
    }
  }
  BookStatus status =
      session.begin(*src_, &book_.zip(), *src_, *entry, info.href, params_, layoutArena_, writer, nullptr,
                    nullptr, layoutScratch_ != nullptr ? &renderArena_ : nullptr);
#else
  BookStatus status = session.begin(*src_, &book_.zip(), *src_, *entry, info.href, params_, layoutArena_, writer);
#endif
  bool stopped = false;
  while (status == BookStatus::Ok && !session.done()) {
    status = session.step(1);
    if (status == BookStatus::Ok && !session.done() && session.pagesEmitted() >= untilPages && stop && stop()) {
      stopped = true;
      break;
    }
  }
  const uint32_t built = session.pagesEmitted();
  const uint32_t before = info.laidOut ? info.pages : 0;
  bool saved = false;
  if (status == BookStatus::Ok && session.done()) {
    writer.setTotalChars(session.totalChars());
    saved = writer.finish();
    if (saved) info.partial = false;
  } else if (status == BookStatus::Ok && stopped && built > before) {
    writer.setTotalChars(0);
    saved = writer.suspend(static_cast<uint32_t>(session.bytesConsumed()), static_cast<uint32_t>(session.bytesTotal()));
    if (saved) info.partial = true;
  } else {
    store_->endWrite();  // not better than the pages we have: drop it
    store_->remove(target.c_str());
  }
  session.abort();
  info.layoutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  info.layoutHighWater = layoutArena_.highWater();
  info.bufferHighWater = layoutScratch_ != nullptr ? renderArena_.highWater() - xmlPoolSize_ : 0;
#if XO_ENGINE
  if (xmlPoolSize_ > 0) {
    info.xmlPoolPeak = freeink::book::XmlSax::poolPeak();
    info.xmlHeapPeak = freeink::book::XmlSax::heapPeak();
    freeink::book::XmlSax::setPool(nullptr, 0);
  }
#endif
  layoutArena_.reset();
  if (layoutScratch_ != nullptr) initRenderArena(false);
  if (saved) {
    if (info.laidOut && info.cacheName != target) store_->remove(info.cacheName.c_str());
    info.cacheName = target;
    info.pages = built;
  } else if (!info.laidOut || status != BookStatus::Ok) {
    if (status == BookStatus::Ok) status = BookStatus::IoError;
    info.status = status;
  }
  info.laidOut = true;
  return info;
}

bool Reader::openPage(size_t chapterIndex, uint32_t pageIndex, Page* page, size_t* mark) {
  // A partial chapter serves the pages built so far: no full layout here
  // (it ran before the refresh and undid the stepwise build).
  const ChapterInfo& info = chapters_[chapterIndex].laidOut && chapters_[chapterIndex].pages > pageIndex
                                ? chapters_[chapterIndex]
                                : buildChapter(chapterIndex, pageIndex + 1, [] { return true; });
  if (pageIndex >= info.pages) return false;
  indexArena_.reset();
  PageCacheReader reader;
  if (openCacheReader(reader, *store_, info.cacheName.c_str(), generation_, indexArena_, lazyIndex()) != BookStatus::Ok) return false;
  *mark = renderArena_.mark();
  return reader.readPage(pageIndex, renderArena_, page) == BookStatus::Ok;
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

#if XO_ENGINE
void Reader::imageLevelsName(const PageImage& image, char* out, size_t cap) {
  const uint32_t h = fnv1a(image.href, strlen(image.href));
  snprintf(out, cap, "img2_%08x_%ux%u.lvl", static_cast<unsigned>(h), image.width, image.height);
}

namespace {
struct LevelWriter {
  CacheStorage* store;
  uint16_t width;
  uint16_t rowsDone;
  int16_t* err;
  int16_t* errNext;
  uint8_t* packed;
  bool ok;
  static bool onRow(void* user, uint16_t y, const uint8_t* gray, uint16_t width) {
    auto* self = static_cast<LevelWriter*>(user);
    if (y != self->rowsDone) return true;  // rows arrive in order; ignore repeats
    const uint16_t w = width < self->width ? width : self->width;
    ditherRowLevels4(gray, w, self->err, self->errNext, self->packed);
    const uint32_t bpr = (self->width + 3u) / 4u;
    self->ok = self->ok && self->store->write(self->packed, bpr);
    ++self->rowsDone;
    return self->ok;
  }
};
}  // namespace

bool Reader::ensureImageLevels(const PageImage& image) {
  char name[48];
  imageLevelsName(image, name, sizeof(name));
  const uint32_t bpr = (image.width + 3u) / 4u;
  if (store_->exists(name) && store_->fileSize(name) == static_cast<int64_t>(bpr) * image.height) return true;
  // The decode (a PNG needs about 45-55 KB) runs in the layout scratch when
  // there is one (CrossPoint's lent frame buffer), else in the work block.
  Arena scratchArena;
  if (layoutScratch_ != nullptr) scratchArena.init(layoutScratch_, layoutScratchSize_);
  Arena& arena = layoutScratch_ != nullptr ? scratchArena : renderArena_;
  const size_t mark = arena.mark();
  LevelWriter w{store_, image.width, 0,
                arena.allocArray<int16_t>(image.width + 2u), arena.allocArray<int16_t>(image.width + 2u),
                static_cast<uint8_t*>(arena.alloc(bpr, 1)), true};
  if (w.err == nullptr || w.errNext == nullptr || w.packed == nullptr || !store_->beginWrite(name)) {
    arena.release(mark);
    return false;
  }
  memset(w.err, 0, (image.width + 2u) * sizeof(int16_t));
  const BookStatus st = ImageRenderer::render(*src_, book_.zip(), image, arena, LevelWriter::onRow, &w);
  // Rows the decoder did not deliver stay white.
  memset(w.packed, 0, bpr);
  while (w.ok && w.rowsDone < image.height) {
    w.ok = store_->write(w.packed, bpr);
    ++w.rowsDone;
  }
  const bool ok = store_->endWrite() && w.ok && st == BookStatus::Ok;
  arena.release(mark);
  if (!ok) store_->remove(name);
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
#endif

bool Reader::beginPage(size_t chapterIndex, uint32_t pageIndex) {
  if (pageOpen_) endPage();
#if XO_ENGINE
  // With a kept glyph store, a page with images needs the whole block for
  // the decode: then the kept glyphs are dropped.
  if (options_.keptGlyphStore > 0) initRenderArena(false);
#endif
  if (!openPage(chapterIndex, pageIndex, &openPage_, &openMark_)) return false;
  pageOpen_ = true;
#if !defined(ARDUINO)
  if (getenv("XO_PAGE_TRACE") != nullptr) fprintf(stderr, "[page] data %zu B\n", renderArena_.mark() - openMark_);
#endif
#if XO_ENGINE
  if (options_.keptGlyphStore > 0 && layoutScratch_ == nullptr && openPageHasImages()) {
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
    if (image.href != nullptr && strncmp(image.href, "#xo:", 4) != 0) ensureImageLevels(image);
  }
  drawList_ = DrawList{};
  const bool keep = options_.keptGlyphStore > 0 && workFront() < layoutBuf_.size() && !openPageHasImages();
  if (family_ != nullptr && keep) {
    // One-pass drawing: no draw list; the glyph store at the end of the
    // work block keeps glyphs from earlier pages.
    constexpr size_t kWants = 256 * 16;  // requests for glyphs not kept; more are read one by one
    auto* wants = static_cast<uint8_t*>(renderArena_.alloc(kWants, alignof(max_align_t)));
    family_->beginPageGlyphs(layoutBuf_.data() + workFront(), layoutBuf_.size() - workFront(), true, wants,
                             wants != nullptr ? kWants : 0);
    family_->prewarmPage(openPage_);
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
#endif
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
#if XO_ENGINE
  if (parts != Parts::ImagesOnly) {
    if (drawList_.complete) {
      PageRenderer::replay(drawList_, target);
    } else {
      PageRenderer::renderText(openPage_, fonts_, target, nullptr, params_.fine,
                               drawList_.items != nullptr ? &drawList_ : nullptr);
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
#else
  (void)parts;
  return PageRenderer::render(openPage_, fonts_, *src_, book_.zip(), renderArena_, target);
#endif
}

void Reader::endPage() {
  if (!pageOpen_) return;
#if XO_ENGINE
  if (family_ != nullptr) family_->endPageGlyphs();
#endif
  renderArena_.release(openMark_);
  pageOpen_ = false;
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
