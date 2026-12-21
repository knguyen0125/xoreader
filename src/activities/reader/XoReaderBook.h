#pragma once

// XOReader proof of concept: CrossPoint's EPUB reader lays out and draws
// pages with the XOReader engine (../crosspoint-plugin) instead of Section
// and Page. Built only in env:xoreader (XO_ENGINE).

#if XO_ENGINE

#include <cstdint>
#include <memory>
#include <string>

#include "reader.h"  // xo::Reader (XoReaderCore)

class GfxRenderer;

// One open book: the engine, its fonts, its SD files and its page cache.
// Opened once per book and kept while the reader is open.
class XoReaderBook {
 public:
  struct Layout {
    uint16_t sizePt = 14;
    int16_t marginTop = 20;
    int16_t marginRight = 24;
    int16_t marginBottom = 20;
    int16_t marginLeft = 24;
    std::string align = "justify";  // xo::Options::align
    std::string lineHeight = "book";
    bool hyphenate = false;
    bool operator==(const Layout& o) const {
      return sizePt == o.sizePt && marginTop == o.marginTop && marginRight == o.marginRight &&
             marginBottom == o.marginBottom && marginLeft == o.marginLeft && align == o.align &&
             lineHeight == o.lineHeight && hyphenate == o.hyphenate;
    }
  };

  // The open book for `epubPath` with `layout`, opening it (and closing
  // another) when needed. nullptr when it cannot open (logged).
  static XoReaderBook* get(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer);
  // Frees the open book (leaving the reader).
  static void close();
  // Closes the book and deletes the engine's cache folder for `epubPath`
  // (page layouts, unzipped chapters, CSS and images).
  static void deleteCache(const std::string& epubPath);

  xo::Reader& reader() { return *reader_; }
  // True when chapter `index` needs no layout (in memory or in the cache).
  bool chapterReady(size_t index) { return reader_->chapterReady(index); }
  // Lays out chapter `index` in the lent frame buffer: the screen content is
  // lost, so the caller draws the page next.
  uint32_t layoutChapter(size_t index, GfxRenderer& renderer);
  // Frees the engine's rebuildable font memory (style tables, open font
  // files); they load again on use. For features that need memory for a
  // while (endnotes, dictionary), and before a layout when memory is low.
  void trimMemory();
  // Draws page `page` of chapter `index` into the renderer's frame buffer
  // (black and white, portrait). The caller refreshes the display.
  bool drawPage(GfxRenderer& renderer, size_t index, uint32_t page);

  ~XoReaderBook();

 private:
  XoReaderBook() = default;
  bool open(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer);

  struct Files;
  std::unique_ptr<Files> files_;
  std::unique_ptr<xo::CpFamily> fonts_;
  std::unique_ptr<xo::Reader> reader_;
  std::string path_;
  Layout layout_;
};

#endif  // XO_ENGINE
