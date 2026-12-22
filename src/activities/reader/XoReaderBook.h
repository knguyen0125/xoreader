#pragma once

// XOReader proof of concept: CrossPoint's EPUB reader lays out and draws
// pages with the XOReader engine (the folder xoreader/) instead of Section
// and Page. Built only in env:xoreader (XO_ENGINE).

#if XO_ENGINE

#include <cstdint>
#include <functional>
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
    std::string fontDir;            // a folder with the .cpfont files of one family
    std::string align = "justify";  // these are the ones of xo::Options
    std::string lineHeight = "book";
    bool hyphenate = false;
    bool bookStyle = true;
    bool focusReading = false;
    bool dropCaps = true;
    bool smallCaps = true;
    bool oldstyleFigures = true;
    bool ligatures = true;
    uint8_t wordSpacingPct = 100;
    int8_t letterSpacingQ = 0;
    int16_t indentPct = -1;
    uint8_t paragraphGapPct = 0;
    bool operator==(const Layout&) const = default;
  };

  // The open book for `epubPath` with `layout`, opening it (and closing
  // another) when needed. nullptr when it cannot open (logged).
  static XoReaderBook* get(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer);
  // The open book, or nullptr.
  static XoReaderBook* current();
  // Another screen opens over the reader and needs memory: a paused layout
  // ends (about 55 KB). Its pages so far stay. Call with the RenderLock.
  static void freeForOthers();
  // Frees the open book (leaving the reader).
  static void close();
  // Closes the book and deletes the engine's cache folder for `epubPath`
  // (page layouts, unzipped chapters, CSS and images).
  static void deleteCache(const std::string& epubPath);

  xo::Reader& reader() { return *reader_; }
  const std::string& path() const { return path_; }
  const Layout& layout() const { return layout_; }
  // Differs for each book and each layout setting opened.
  uint32_t serial() const { return serial_; }

  // All of these use the lent frame buffer: the screen content is lost, so
  // the caller draws the page next.
  //
  static constexpr uint32_t kNoChar = UINT32_MAX;
  // What must exist of a chapter before its page can show.
  struct Want {
    uint32_t page = 0;
    std::string id;  // not empty: the page with this element instead
    // Not kNoChar: the page with this character of the chapter's text, unless
    // `page` starts with it (the layout is the same as before).
    uint32_t textAt = kNoChar;
    bool all = false;  // the whole chapter (its last page, a percentage)
  };
  // Lays out as much of chapter `index` as `want` needs. A short chapter is
  // laid out completely; of a long one, the rest comes in prepareAhead().
  // False: `limitMs` passed and `want` is not there yet; show the user a
  // box, then call again with 0 (no limit).
  bool openChapter(GfxRenderer& renderer, size_t index, const Want& want, uint32_t limitMs);
  const xo::ChapterInfo& chapter(size_t index) { return reader_->findChapter(index); }

  // Completes chapter `current`, then lays out the next kChaptersAhead ones,
  // with their images. `stop` is asked all the time; after it says yes, the
  // work ends in a moment and the next call goes on with it. True: nothing
  // is left to do. `usedScreen`: the frame buffer was used.
  static constexpr size_t kChaptersAhead = 4;
  // The same for one chapter at a time (XoPrepareActivity): the book data
  // stays in memory until endPrepare(); draw no page of the book in between.
  // False: stopped.
  bool prepareChapter(GfxRenderer& renderer, size_t index, const std::function<bool()>& stop);
  void endPrepare();
  bool prepareAhead(GfxRenderer& renderer, size_t current, const std::function<bool()>& stop, bool* usedScreen);
  // Frees the engine's rebuildable font memory (style tables, open font
  // files); they load again on use. For features that need memory for a
  // while (endnotes, dictionary), and before a layout when memory is low.
  void trimMemory();
  // Draws page `page` of chapter `index` into the renderer's frame buffer
  // (black and white, portrait). The caller refreshes the display. `base`: the
  // first frame of a page in gray levels, then drawPageGrays() after its refresh.
  bool drawPage(GfxRenderer& renderer, size_t index, uint32_t page, bool base = false);
  // Shows the gray levels over that frame, then puts the frame back into the
  // frame buffer; `drawOver` draws what is not the page's (status bar). `text`:
  // also the gray edges of the text (after base = true), else only the images.
  // An image always needs this: in the first frame all its grays are black.
  bool drawPageGrays(GfxRenderer& renderer, size_t index, uint32_t page, bool text,
                     const std::function<void()>& drawOver);
  // The page that drawPage drew last has an image.
  bool drawnImages() const { return drawnImages_; }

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
  // A sample text with other settings than the open book's (its font files are
  // used): lay it out for the height of the area, then draw it at `top`.
  bool layoutSample(GfxRenderer& renderer, const Layout& layout, const char* xhtml, const char* css, int16_t height);
  bool drawSample(GfxRenderer& renderer, int16_t top);

  // Draws page `page` of chapter `index` with the mark, and panel page
  // `panelPage` over it.
  bool drawPanel(GfxRenderer& renderer, size_t index, uint32_t page, uint32_t panelPage);
  static void drawMark(GfxRenderer& renderer, const Box& box);
  // The page for Want::textAt in a chapter that has its layout, or -1.
  int32_t pageForText(size_t index, const Want& want);
  // The first character of the page that drawPage drew last, or kNoChar.
  uint32_t drawnTextAt() const { return drawnTextAt_; }
  // The page with the element `id` in a chapter that has its layout, or -1.
  int32_t pageForAnchor(size_t index, const std::string& id) { return reader_->pageForAnchor(index, id.c_str()); }

  ~XoReaderBook();

 private:
  XoReaderBook() = default;
  bool open(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer);

  void logLayout(const char* what, size_t index, uint32_t t0) const;
  uint32_t serial_ = 0;
  bool preparing_ = false;

  struct Files;
  std::unique_ptr<Files> files_;
  std::unique_ptr<xo::CpFamily> fonts_;
  std::unique_ptr<xo::Reader> reader_;
  xo::Reader::PanelBox panelBox() const;
  void readLinks();

  std::string path_;
  Layout layout_;
  uint32_t drawnTextAt_ = kNoChar;
  bool drawnImages_ = false;
  std::vector<Link> links_;
  bool cacheDeleted_ = false;
  xo::Reader::PanelPlace place_;
  Box mark_{};
};

#endif  // XO_ENGINE
