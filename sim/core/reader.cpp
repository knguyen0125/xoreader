#include "reader.h"

#include <render/PageRenderer.h>
#include <text/hyph_en_us.h>

#include <chrono>
#include <cstdio>
#include <cstring>

namespace xo {

using namespace freeink::book;
using freeink::font::StyleBold;
using freeink::font::StyleItalic;
using freeink::font::StyleNone;

const char* renderModeName(RenderMode mode) {
  switch (mode) {
    case RenderMode::FreeInkDither: return "freeink-dither";
    case RenderMode::Aa4: return "aa4";
    case RenderMode::Bw: return "bw";
  }
  return "?";
}

namespace {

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
  return css;
#else
  (void)o;
  return std::string();
#endif
}

Reader::Reader() = default;
Reader::~Reader() = default;

bool Reader::open(const std::string& epubPath, const Options& options, std::string* error) {
  options_ = options;
  bookBuf_.assign(budget_.book, 0);
  layoutBuf_.assign(budget_.layout, 0);
  renderBuf_.assign(budget_.render, 0);
  sheetBuf_.assign(budget_.sheet, 0);
  indexBuf_.assign(64 * 1024, 0);
  bookArena_.init(bookBuf_.data(), bookBuf_.size());
  layoutArena_.init(layoutBuf_.data(), layoutBuf_.size());
  renderArena_.init(renderBuf_.data(), renderBuf_.size());
  sheetArena_.init(sheetBuf_.data(), sheetBuf_.size());
  indexArena_.init(indexBuf_.data(), indexBuf_.size());

  if (!source_.open(epubPath)) {
    *error = "cannot open " + epubPath;
    return false;
  }
  const BookStatus status = book_.open(source_, bookArena_, layoutArena_);
  layoutArena_.reset();
  if (status != BookStatus::Ok) {
    *error = std::string("book open: ") + bookStatusName(status);
    return false;
  }

  // Book stylesheet from every CSS item in the manifest.
  CssStylesheetBuilder builder;
  builder.begin(sheetArena_);
  for (size_t m = 0; m < book_.manifestCount(); ++m) {
    const ManifestItem* item = book_.manifestItem(m);
    if (strcmp(item->mediaType, "text/css") != 0) continue;
    const ZipEntry* entry = book_.zip().find(item->href);
    if (entry == nullptr) continue;
    builder.addSheet(source_, *entry, layoutArena_);
    layoutArena_.reset();
    ++cssSheets_;
  }
  sheet_ = builder.finish();
  cssSkipped_ = builder.skippedSheets();

  if (!loadFonts(error)) return false;
  if (options_.hyphenate) hyphenator_.init(k_hyph_en_us, k_hyph_en_us_size);

  params_.pageWidth = options_.pageWidth;
  params_.pageHeight = options_.pageHeight;
  params_.baseSizePx = options_.sizePx;
  params_.font = &fonts_;
  params_.stylesheet = &sheet_;
#if XO_ENGINE
  // The built-in root alignment is left, as in browsers; the reader's
  // alignment comes from the user stylesheet.
  params_.defaultAlign = TextAlign::Left;
  userCss_ = userStylesheetText(options_);
  if (!userCss_.empty()) {
    CssStylesheetBuilder userBuilder;
    if (userBuilder.begin(sheetArena_, CssOrigin::User, 16, 32)) {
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

  // One cache folder for each book file.
  const uint32_t bookId = fnv1a(epubPath.data(), epubPath.size()) ^ static_cast<uint32_t>(source_.size());
  char folder[32];
  snprintf(folder, sizeof(folder), "/book_%08x", bookId);
  if (!cache_.init(options_.cacheDir + folder)) {
    *error = "cannot create cache folder " + options_.cacheDir + folder;
    return false;
  }

  chapters_.clear();
  for (size_t s = 0; s < book_.spineCount(); ++s) {
    ChapterInfo info;
    info.href = book_.spineItem(s)->href;
    char name[64];
    pageCacheName(static_cast<uint16_t>(s), generation_, name, sizeof(name));
    info.cacheName = name;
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
    if (prev != 0) width += fonts_.kerning(prev, cp, sizePx, style);
    width += fonts_.advance(cp, sizePx, style);
    prev = cp;
    i += n;
  }
  return width;
}

bool Reader::loadFonts(std::string* error) {
  if (!options_.cpfontDir.empty()) {
    cpfont_ = std::make_unique<CpFamily>();
    if (!cpfont_->loadDir(options_.cpfontDir, error)) return false;
    fonts_.add(cpfont_->face(0), StyleNone);
    fonts_.add(cpfont_->face(1), StyleBold);
    fonts_.add(cpfont_->face(2), StyleItalic);
    fonts_.add(cpfont_->face(3), static_cast<uint8_t>(StyleBold | StyleItalic));
    fontDescription_ = "cpfont " + options_.cpfontDir + ": " + cpfont_->describe();
    fontPrint_ = cpfont_->fingerprint();
    return true;
  }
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
}

const ChapterInfo& Reader::layoutChapter(size_t index) {
  ChapterInfo& info = chapters_[index];
  if (info.laidOut) return info;
  info.laidOut = true;

  // A complete cache file from an earlier run is reused, as on a device.
  PageCacheReader existing;
  indexArena_.reset();
  if (cache_.exists(info.cacheName.c_str()) &&
      existing.open(cache_, info.cacheName.c_str(), generation_, indexArena_) == BookStatus::Ok &&
      !existing.isPartial()) {
    info.pages = existing.pageCount();
    return info;
  }

  const ZipEntry* entry = book_.zip().find(info.href.c_str());
  if (entry == nullptr) {
    info.status = BookStatus::NotFound;
    return info;
  }
  indexArena_.reset();
  layoutArena_.init(layoutBuf_.data(), layoutBuf_.size());  // also resets the high-water mark
  PageCacheWriter writer;
  if (!writer.begin(cache_, info.cacheName.c_str(), generation_, indexArena_)) {
    info.status = BookStatus::IoError;
    return info;
  }
  uint32_t pages = 0;
  uint32_t totalChars = 0;
  const auto t0 = std::chrono::steady_clock::now();
  info.status = ChapterLayout::layout(source_, book_.zip(), *entry, info.href.c_str(), params_, layoutArena_,
                                      writer, &pages, &totalChars);
  writer.setTotalChars(totalChars);
  const bool finished = writer.finish();
  info.layoutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  info.layoutHighWater = layoutArena_.highWater();
  if (info.status == BookStatus::Ok && !finished) info.status = BookStatus::IoError;
  info.pages = writer.pageCount();
  layoutArena_.reset();
  return info;
}

bool Reader::openPage(size_t chapterIndex, uint32_t pageIndex, Page* page, size_t* mark) {
  const ChapterInfo& info = layoutChapter(chapterIndex);
  if (pageIndex >= info.pages) return false;
  indexArena_.reset();
  PageCacheReader reader;
  if (reader.open(cache_, info.cacheName.c_str(), generation_, indexArena_) != BookStatus::Ok) return false;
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

bool Reader::renderPage(size_t chapterIndex, uint32_t pageIndex, RenderMode mode, Image* out) {
  Page page{};
  size_t mark = 0;
  if (!openPage(chapterIndex, pageIndex, &page, &mark)) return false;

  const int w = options_.pageWidth;
  const int h = options_.pageHeight;
  out->width = w;
  out->height = h;
  out->gray.assign(static_cast<size_t>(w) * h, 255);

  BookStatus status;
  if (mode == RenderMode::FreeInkDither) {
    const int rowBytes = (w + 7) / 8;
    std::vector<uint8_t> fb(static_cast<size_t>(rowBytes) * h, 0xFF);  // set bit = white
    FrameTarget target{fb.data(), static_cast<int16_t>(w), static_cast<int16_t>(h),
                       static_cast<int16_t>(rowBytes), FrameFormat::Mono1Dithered, FrameRotation::None};
    status = PageRenderer::render(page, fonts_, source_, book_.zip(), renderArena_, target);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const bool white = fb[static_cast<size_t>(y) * rowBytes + x / 8] & (0x80 >> (x % 8));
        out->gray[static_cast<size_t>(y) * w + x] = white ? 255 : 0;
      }
    }
  } else {
    std::vector<uint8_t> fb(static_cast<size_t>(w) * h, 255);
    FrameTarget target{fb.data(), static_cast<int16_t>(w), static_cast<int16_t>(h), static_cast<int16_t>(w),
                       FrameFormat::Gray8, FrameRotation::None};
    status = PageRenderer::render(page, fonts_, source_, book_.zip(), renderArena_, target);
    for (size_t i = 0; i < fb.size(); ++i) {
      const uint8_t lv = level4(fb[i]);
      out->gray[i] = mode == RenderMode::Aa4 ? kLevelGray[lv] : (lv ? 0 : 255);
    }
  }
  renderArena_.release(mark);
  return status == BookStatus::Ok;
}

}  // namespace xo
