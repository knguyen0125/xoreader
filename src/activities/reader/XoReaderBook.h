#pragma once

// XOReader proof of concept: CrossPoint's EPUB reader lays out and draws
// pages with the XOReader engine (the folder xoreader/) instead of Section
// and Page. Built only in env:xoreader (XO_ENGINE).

#if XO_ENGINE

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "prepare_plan.h"
#include <TtfFamily.h>

#include "reader.h"  // xo::Reader (XoReaderCore)

class GfxRenderer;

// One open book: the engine, its fonts, its SD files and its page cache.
// Opened once per book and kept while the reader is open.
// Adds the .cpfont files of a folder whose size is wanted (all: nullptr), and its
// word lists. `paths`: gets the names of the font files. The number of files.
int xoAddFontFiles(xo::CpFamily& fonts, const std::string& fontDir, const std::function<bool(int pt)>& wanted, std::vector<std::string>* paths);

class XoReaderBook {
 public:
  struct Layout {
    int16_t pageWidth = 480;  // of the screen as it is held
    int16_t pageHeight = 800;
    uint16_t sizePt = 14;
    int16_t marginTop = 20;
    int16_t marginRight = 24;
    int16_t marginBottom = 20;
    int16_t marginLeft = 24;
    std::string fontDir;            // a folder with the .cpfont files of one family; "": the font of the firmware
    std::string align = "justify";  // these are the ones of xo::Options
    std::string lineHeight = "book";
    bool hyphenate = false;
    bool bookStyle = true;
    bool focusReading = false;
    uint8_t vertical = 0;  // vertical lines in Chinese and Japanese books: 0 as the book asks, 1 always, 2 never
    bool dropCaps = true;
    bool smallCaps = true;
    bool oldstyleFigures = true;
    bool ligatures = true;
    uint8_t images = 0;
    bool dotImages = false;  // black and white dots, no second refresh for the grays
    uint8_t wordSpacingPct = 100;
    int8_t trackingPct = 0;
    int16_t indentPct = -1;
    uint8_t paragraphGapPct = 0;
    bool ttf = false;                // the folder has TTF or OTF files
    xo::TtfFamily::Weights weights;  // of a variable one
    uint32_t backups = 0;            // xoScripts::print: the backup fonts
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
  // A backup font needs an index first, or more memory than there is now: open
  // the book again (close, then get), and get() makes the font ready.
  // The scripts that the book has so far, one bit for each (letterKinds).
  uint32_t kinds() const { return reader_ != nullptr ? reader_->bookKinds() : 0; }
  // Makes the index of the font for a script when it has none, with a message. No book may be open.
  static void readyFont(int kind, const std::string& mainDir, GfxRenderer& renderer);
  // The same for all fonts that the open book asked for: it closes and opens again.
  // nullptr: it did not open.
  static XoReaderBook* readyFonts(GfxRenderer& renderer);
  // Letters of the page drawn last are not there: the memory had no piece that is large
  // enough to draw them. After close() and get() it is whole again.
  bool lettersMissing() const { return fonts_ != nullptr && fonts_->lettersMissing(); }
  bool wantsFonts() const { return reader_ != nullptr && reader_->wantsFonts(); }
  // Closes the book and deletes the engine's cache folder for `epubPath`
  // (page layouts, unzipped chapters, CSS and images).
  static void deleteCache(const std::string& epubPath);
  // The cache folder of a book.
  static std::string folderOf(const std::string& epubPath);
  // At the start of the device, before a font file is open: ends the work of
  // joinFonts() (XoOnePiece.h).
  static void fontsAtStart();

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
    // Not kNoChar: the page with this character of the chapter's text. `page`
    // counts when more pages have it (pages with only an image).
    uint32_t textAt = kNoChar;
    bool all = false;  // the whole chapter (its last page, a percentage)
  };
  // Lays out as much of chapter `index` as `want` needs. A short chapter is
  // laid out completely; of a long one, the rest comes in prepareAhead().
  // False: `limitMs` passed and `want` is not there yet; show the user a
  // box, then call again with 0 (no limit).
  bool openChapter(GfxRenderer& renderer, size_t index, const Want& want, uint32_t limitMs);
  const xo::ChapterInfo& chapter(size_t index) { return reader_->findChapter(index); }

  // Completes chapter `current`, then lays out chapters around it, with their
  // images: `ahead` after it and one before (xo::PreparePlan). `stop` is asked all the time; after it says yes, the
  // work ends in a moment and the next call goes on with it. True: nothing
  // is left to do. `usedScreen`: the frame buffer was used.
  // The same for one chapter at a time (XoPrepareActivity): the book data
  // stays in memory until endPrepare(); draw no page of the book in between.
  // False: stopped.
  // images = false: only the text.
  bool prepareChapter(GfxRenderer& renderer, size_t index, const std::function<bool()>& stop, bool images = true);
  void endPrepare();
  // `page`: the one that shows.
  bool prepareAhead(GfxRenderer& renderer, size_t current, uint32_t page, unsigned ahead, const std::function<bool()>& stop,
                    bool* usedScreen);
  // The weight of the font can be set (a variable TTF font).
  bool hasWeights() const {
    uint32_t least = 0, most = 0;
    return ttf_ != nullptr && ttf_->range(&least, &most);
  }
  // A TTF font: new letters of the next pages are not drawn yet.
  bool wantsLetters(size_t index, uint32_t page) const {
    return ttf_ != nullptr && (lettersOf_ != index || page + 1 > lettersTo_ || page < lettersFrom_) && page + 1 < reader_->pagesOf(index);
  }
  // Frees the engine's rebuildable font memory (style tables, open font
  // files); they load again on use. For features that need memory for a
  // while (endnotes, dictionary), and before a layout when memory is low.
  void trimMemory();
  // Draws page `page` of chapter `index` into the renderer's frame buffer
  // (black and white, portrait). The caller refreshes the display. `base`: the
  // first frame of a page in gray levels. `grays`: drawPageGrays() comes next,
  // so the page stays open when it has grays. `early`: a large image that was
  // never shown takes up to 2 s. Then the page shows with an empty frame first:
  // early(true) draws what is over the page and starts its refresh, and the
  // image is decoded meanwhile. early(false) only draws.
  bool drawPage(GfxRenderer& renderer, size_t index, uint32_t page, bool base = false, bool grays = false,
                const std::function<void(bool)>& early = {});
  // Shows the gray levels over that frame, then puts the frame back into the
  // frame buffer; `drawOver` draws what is not the page's (status bar). `text`:
  // also the gray edges of the text (after base = true), else only the images.
  // An image always needs this: in the first frame all its grays are black.
  // The refresh of the first frame can still run (displayBufferAsync). A press
  // (`pressed`) ends the work early.
  void drawPageGrays(GfxRenderer& renderer, size_t index, bool text, const std::function<void()>& drawOver,
                     const std::function<bool()>& pressed);
  // The page that drawPage drew last has an image.
  bool drawnImages() const { return drawnImages_ && !layout_.dotImages; }
  bool fontFailed() const { return fontFailed_; }  // Noto Sans is in the place of the selected font
  bool drawnVertical() const { return drawnVertical_; }  // its lines go down, the first one is at the right
  bool drawnToLeft() const { return drawnToLeft_; }  // a page in Hebrew or Arabic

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
    int16_t height;   // of a word in a vertical line, else 0
    int16_t top() const { return static_cast<int16_t>(baselineY - sizePx * 7 / 8); }
    int16_t tall() const { return static_cast<int16_t>(height > 0 ? height : sizePx * 7 / 8 + sizePx / 3); }
    uint16_t textAt;  // in PageWords::text, up to its zero byte
    bool hyphen;      // goes on in the next word (cut at the line end)
    uint32_t from, to;  // its place in the chapter's text; from = to: none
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
  // `count`: what stands at the edge of the panel after its page number ("3 of 5").
  bool drawPanel(GfxRenderer& renderer, size_t index, uint32_t page, uint32_t panelPage, const char* count = "");
  // drawPage: something lies over the page outside these rows, so no line is cut there
  // (0, 0: nothing). It counts until the next call.
  void showLinesBetween(int16_t top, int16_t bottom) { linesFrom_ = top, linesTo_ = bottom; }
  static void drawMark(GfxRenderer& renderer, const Box& box);
  // The page for Want::textAt in a chapter that has its layout, or -1.
  int32_t pageForText(size_t index, const Want& want);
  // The places in the chapter's text (Page::charStart) of the page that
  // drawPage drew last, or kNoChar: its first character, and where the text of
  // the page starts and ends.
  uint32_t drawnTextAt() const { return drawnTextAt_; }
  bool drawnTextHas(uint32_t at) const {
    return drawnTextAt_ != kNoChar && (at == drawnTextAt_ || (at >= drawnTextFrom_ && at < drawnTextEnd_));
  }
  // Appends the text of a page between two places. True: its last word goes
  // on on the next page. The screen content is lost.
  bool pageText(GfxRenderer& renderer, size_t index, uint32_t page, uint32_t from, uint32_t to, std::string* out);
  // The text between two places on the pages `first` to `last`, with the
  // punctuation around it (moves the places). False: longer than `limit`.
  bool clipText(GfxRenderer& renderer, size_t index, uint32_t first, uint32_t last, uint32_t* from, uint32_t* to,
                size_t limit, std::string* out);
  // Parts of the text of the chapter on the screen that drawPage and
  // drawPageGrays mark (clippings).
  using Range = std::pair<uint32_t, uint32_t>;
  void setHighlights(size_t index, std::vector<Range> ranges) {
    highlightChapter_ = index;
    highlights_ = std::move(ranges);
  }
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
  // `onlyPt`: the sizes that a text of this size uses; 0: all.
  int addFontFiles(const std::string& fontDir, int onlyPt = 0);
  xo::CpFamily::KindFont addKind(int kind, GfxRenderer& renderer);
  std::vector<std::weak_ptr<xo::TtfFamily>> backups_;  // those that are open now
  std::function<bool()> stopLetters_;
  std::shared_ptr<xo::TtfFamily> openBackup(const std::string& dir, GfxRenderer& renderer);
  std::shared_ptr<xo::TtfFamily> ttf_;  // the font draws its letters itself
  // Draws the letters of the next pages, so that a page turn finds them. False: stopped.
  bool lettersAhead(GfxRenderer& renderer, size_t index, uint32_t page, const std::function<bool()>& stop, bool* usedScreen);
  size_t lettersOf_ = SIZE_MAX;                  // the chapter
  uint32_t lettersFrom_ = 0, lettersTo_ = 0;     // pages whose letters are drawn
  std::unique_ptr<xo::CpFamily> fonts_;
  // The font files of which nobody knows if they are in one piece, and the ones
  // that are not (slow to read).
  std::vector<std::string> toCheck_, inPieces_;
  // Copies them into one piece each. False: stopped.
  bool joinFonts(GfxRenderer& renderer, const std::function<bool()>& stop);
  std::unique_ptr<xo::Reader> reader_;
  xo::Reader::PanelBox panelBox() const;
  void readLinks();
  // The panel's frame buffer (800 x 480, 1 bit per pixel), turned as CrossPoint's screens are.
  freeink::book::FrameTarget frame(const GfxRenderer& renderer, freeink::book::FrameFormat format) const;
  void drawHighlights(GfxRenderer& renderer, size_t index);
  size_t highlightChapter_ = 0;
  std::vector<Range> highlights_;

  std::string path_;
  Layout layout_;
  uint32_t drawnTextAt_ = kNoChar;
  uint32_t drawnTextFrom_ = 0;
  uint32_t drawnTextEnd_ = 0;
  bool drawnImages_ = false;
  int16_t linesFrom_ = 0, linesTo_ = 0;
  bool drawnToLeft_ = false;
  bool fontFailed_ = false;
  bool opening_ = false, noRoom_ = false;
  bool drawnVertical_ = false;
  bool grayPageOpen_ = false;  // drawPage left the page open for drawPageGrays
  std::vector<Link> links_;
  bool cacheDeleted_ = false;
  xo::Reader::PanelPlace place_;
  Box mark_{};
};

#endif  // XO_ENGINE
