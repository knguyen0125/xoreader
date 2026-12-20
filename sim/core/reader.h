// XOReader simulator core: FreeInkBook and FreeInkFont, run on a computer
// with Xteink X4 settings. Both front ends (xo-render and xo-sim) use it.
//
// Flow, as on a device: open the EPUB (container, OPF, TOC) and its CSS,
// lay out a chapter once into a page cache file, then read and render pages
// from that cache.
#pragma once

#include <FreeInkBook.h>
#include <render/TtfFont.h>  // profile glyph-cache sizes, then FreeInkFont
#include <cache/PageCache.h>
#include <css/Css.h>
#include <layout/ChapterLayout.h>
#include <text/Hyphenator.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "CpFont.h"
#include "host_storage.h"

namespace xo {

using freeink::book::BookStatus;
using freeink::book::Page;

// How the page reaches the panel.
enum class RenderMode {
  FreeInkDither,  // FreeInkBook Mono1Dithered: its default for 1-bit Xteink panels
  Aa4,            // Gray8 quantized to the X4's 4 levels (B/W pass + gray pass)
  Bw,             // Gray8 quantized to 1 bit, as the X4 B/W pass alone shows it
};
const char* renderModeName(RenderMode mode);

struct Options {
  std::string fontDir = "assets/fonts/Bitter";
  std::string cpfontDir;  // when set: pre-rendered .cpfont family instead of TTF (ADR 0002)
  std::string cacheDir = "out/cache";
  int16_t pageWidth = 480;   // X4 portrait
  int16_t pageHeight = 800;
  uint16_t sizePx = 28;      // about 14 pt at 150 DPI, as CrossPoint's default size
  bool hyphenate = true;     // built-in en-US patterns
  bool justify = true;       // baseline engine only (LayoutParams::defaultAlign)
  // XOReader engine: reader settings become a user-origin stylesheet.
  // A value ending in "!" is forced (!important) over the book's CSS.
  std::string align = "justify";  // book | justify | left, optional "!"
  std::string indent = "book";    // book | <em>, optional "!"
  std::string paraSpace = "book"; // book | <em>, optional "!"
};

// The user stylesheet text for `options` (empty for the baseline engine).
std::string userStylesheetText(const Options& options);

struct ChapterInfo {
  std::string href;
  bool laidOut = false;
  BookStatus status = BookStatus::Ok;
  uint32_t pages = 0;
  double layoutMs = 0;
  size_t layoutHighWater = 0;  // bytes of the layout arena used at peak
  std::string cacheName;
};

struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> gray;  // 0 = black, 255 = white
};

struct ArenaBudget {
  size_t book = 256 * 1024;     // container, OPF, TOC: retained while the book is open
  size_t layout = 192 * 1024;   // one chapter layout
  size_t render = 128 * 1024;   // one page read + images
  size_t sheet = 128 * 1024;    // book stylesheet (XOReader rules and compound selectors)
  size_t glyph = 64 * 1024;     // glyph cache for each font face
};

class Reader {
 public:
  Reader();
  ~Reader();

  bool open(const std::string& epubPath, const Options& options, std::string* error);

  const freeink::book::BookMetadata& metadata() const { return book_.metadata(); }
  size_t chapterCount() const { return chapters_.size(); }
  const ChapterInfo& chapter(size_t index) const { return chapters_[index]; }
  // Lays out the chapter into the page cache if it is not there yet.
  const ChapterInfo& layoutChapter(size_t index);

  // Calls `visit` for each page of the chapter, from the page cache.
  bool forEachPage(size_t chapterIndex, const std::function<bool(const Page&)>& visit);
  bool renderPage(size_t chapterIndex, uint32_t pageIndex, RenderMode mode, Image* out);

  uint32_t cssRules() const { return sheet_.ruleCount; }
  const std::string& userCss() const { return userCss_; }
  uint32_t cssSheets() const { return cssSheets_; }
  uint32_t cssSkipped() const { return cssSkipped_; }
  size_t bookArenaHighWater() const { return bookArena_.highWater(); }
  size_t renderArenaHighWater() const { return renderArena_.highWater(); }
  const ArenaBudget& budget() const { return budget_; }
  const Options& options() const { return options_; }
  const std::string& fontDescription() const { return fontDescription_; }
  // Width of UTF-8 text at a size and style, with kerning, in pixels.
  int measure(const std::string& text, uint16_t sizePx, uint8_t styleFlags);
  bool smallCapsGlyphs() const { return cpfont_ != nullptr && cpfont_->hasSmallCapsBlock(); }
  const freeink::book::LayoutParams& params() const { return params_; }

 private:
  bool loadFonts(std::string* error);
  bool openPage(size_t chapterIndex, uint32_t pageIndex, Page* page, size_t* mark);

  Options options_;
  ArenaBudget budget_;
  std::vector<uint8_t> bookBuf_, layoutBuf_, renderBuf_, sheetBuf_, indexBuf_;
  freeink::book::Arena bookArena_, layoutArena_, renderArena_, sheetArena_, indexArena_;

  HostFileSource source_;
  HostCacheStorage cache_;
  freeink::book::Book book_;
  freeink::book::CssStylesheet sheet_;
  freeink::book::CssStylesheet userSheet_;
  std::string userCss_;
  uint32_t cssSheets_ = 0;
  uint32_t cssSkipped_ = 0;
  freeink::book::Hyphenator hyphenator_;
  freeink::book::LayoutParams params_;
  uint32_t generation_ = 0;

  struct Face {
    std::vector<uint8_t> data;
    std::vector<uint8_t> arenaBuf;
    freeink::font::Arena arena;
    freeink::font::TtfFont font;
  };
  std::vector<std::unique_ptr<Face>> faces_;
  freeink::font::FontChain fonts_;
  std::unique_ptr<CpFamily> cpfont_;
  std::string fontDescription_;
  uint32_t fontPrint_ = 0;

  std::vector<ChapterInfo> chapters_;
};

}  // namespace xo
