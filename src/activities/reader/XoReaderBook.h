#pragma once

// XOReader proof of concept: CrossPoint's EPUB reader lays out and draws
// pages with the XOReader engine (../crosspoint-plugin) instead of Section
// and Page. Built only in env:xoreader (XO_ENGINE).

#if XO_ENGINE

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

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
  // The open book, or nullptr.
  static XoReaderBook* current();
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

  // --- Notes and words (XoPanelActivity). Screen coordinates, portrait. ----
  struct Link {
    std::string file;  // "": this chapter's file
    std::string id;    // "": the file as a whole
    int16_t x, y;
    int16_t width, height;
  };
  struct Word {
    int16_t x, baselineY, width;
    uint16_t sizePx;
    uint16_t textAt;  // in PageWords::text, up to its zero byte
    bool hyphen;      // goes on in the next word (cut at the line end)
  };
  struct PageWords {
    std::vector<Word> words;
    std::string text;  // the words, each with a zero byte: one block, not one per word
    const char* textOf(size_t i) const { return text.c_str() + words[i].textAt; }
  };
  struct Box {
    int16_t x, y, width, height;
  };
  // The links of the page that drawPage drew last. A link over two lines is
  // one entry (its first part).
  const std::vector<Link>& pageLinks() const { return links_; }
  PageWords pageWords(GfxRenderer& renderer, size_t index, uint32_t page);
  // False: the first note of this file takes one pass over the file.
  bool noteFileReady(const std::string& file) const { return file.empty() || reader_->noteFileReady(file); }
  // Where the next panel goes: `mark` is the link or the word it is about,
  // `bottom` the end of the area for the page and the panel.
  void placePanel(const Box& mark, int bottom);
  // Lay a note or a text out for drawPanel. The screen content is lost.
  xo::Reader::NoteResult openNote(GfxRenderer& renderer, size_t index, const std::string& file, const std::string& id);
  bool openText(GfxRenderer& renderer, const std::string& xhtml);
  // Draws page `page` of chapter `index` with the mark, and panel page
  // `panelPage` over it.
  bool drawPanel(GfxRenderer& renderer, size_t index, uint32_t page, uint32_t panelPage);
  static void drawMark(GfxRenderer& renderer, const Box& box);
  // The page with the element `id` in a chapter that has its layout, or -1.
  int32_t pageForAnchor(size_t index, const std::string& id) { return reader_->pageForAnchor(index, id.c_str()); }

  ~XoReaderBook();

 private:
  XoReaderBook() = default;
  bool open(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer);

  struct Files;
  std::unique_ptr<Files> files_;
  std::unique_ptr<xo::CpFamily> fonts_;
  std::unique_ptr<xo::Reader> reader_;
  xo::Reader::PanelBox panelBox() const;
  void readLinks();

  std::string path_;
  Layout layout_;
  std::vector<Link> links_;
  bool cacheDeleted_ = false;
  xo::Reader::PanelPlace place_;
  Box mark_{};
};

#endif  // XO_ENGINE
