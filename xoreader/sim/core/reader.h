// XOReader simulator core: FreeInkBook and FreeInkFont, run on a computer
// with Xteink X4 settings. Both front ends (xo-render and xo-sim) use it.
//
// Flow, as on a device: open the EPUB (its index, see book_index.h) and its CSS,
// lay out a chapter once into a page cache file, then read and render pages
// from that cache.
#pragma once

#include <render/TtfFont.h>  // profile glyph-cache sizes, then FreeInkFont
#include <cache/PageCache.h>
#include <css/Css.h>
#include <layout/ChapterLayout.h>
#include <render/PageRenderer.h>
#include <text/Hyphenator.h>

#include "book_index.h"
#include "mem_block.h"

#include <functional>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "CpFont.h"
#if !defined(ARDUINO)
#include "host_storage.h"
#endif

namespace xo {

using freeink::book::BookStatus;
using freeink::book::Page;

struct Options {
  std::string cpfontDir = "out/fonts/XO-Bitter";     // .cpfont family (ADR 0002)
  std::string cacheDir = "out/cache";
  int16_t pageWidth = 480;   // X4 portrait
  int16_t pageHeight = 800;
  uint16_t sizePt = 14;      // body size in pt at 150 DPI, as CrossPoint and the .cpfont files
  uint16_t sizePx() const { return static_cast<uint16_t>((sizePt * 150 + 36) / 72); }
  bool hyphenate = false;    // built-in en-US patterns; --hyphenate turns them on
  bool antialias = false;    // XOReader: 4 gray levels (--aa); off: black and white, ink at >= 50 % coverage
  bool repeatTableHeader = true;  // XOReader: repeat <thead> rows on continued pages
  // XOReader engine: reader settings become a user-origin stylesheet.
  // A value ending in "!" is forced (!important) over the book's CSS.
  std::string align = "justify";  // book | justify | left, optional "!"
  std::string indent = "book";    // book | <em>, optional "!"
  std::string paraSpace = "book"; // book | <em>, optional "!"
  // XOReader: book (the book's CSS line-height, as a browser) | a number
  // such as 1.4: the reader's line height, which then overrides the book.
  std::string lineHeight = "book";
  // Settings that are no CSS (freeink::book::LayoutParams has the details).
  bool bookStyle = true;         // false: only the built-in stylesheet and the reader's settings
  bool focusReading = false;     // the first letters of each word in bold
  uint8_t vertical = 0;          // vertical lines in Chinese and Japanese books: 0 as the book asks, 1 always, 2 never
  bool dropCaps = true;
  bool smallCaps = true;
  bool oldstyleFigures = true;
  bool ligatures = true;
  uint8_t images = 0;  // 1: the description of an image in its place, 2: no images
  uint8_t wordSpacingPct = 100;
  bool evenLines = true;         // justified text: the breaks of a paragraph chosen together (false: line by line)
  int8_t trackingPct = 0;        // -5 to 5: space between letters, in % of the text size
  int16_t indentPct = -1;        // first-line indent, % of the font size; -1: the book's
  uint8_t paragraphGapPct = 0;   // smallest gap after a paragraph, % of the line height
  // Page margins in px; -1 keeps the engine default (24 left/right, 20 top/bottom).
  // A host firmware (CrossPoint) sets them from its screen margins and status bar.
  // Bytes at the end of the work block that keep glyph bitmaps from page to
  // page (a cross-page glyph cache). For hosts that draw each page in one
  // pass: no draw list (no AA gray passes from it). 0: a store per page and
  // a draw list (the spike, host tools).
  size_t keptGlyphStore = 0;
  // Keep the book data (BookIndex), the stylesheet and the page
  // index block only while a chapter is laid out or an image is decoded;
  // showing cached pages needs none of them. Needs setLayoutScratch() around
  // layoutChapter() and beginPage(). For CrossPoint on the X4.
  bool leanMemory = false;
  int16_t marginTop = -1;
  int16_t marginRight = -1;
  int16_t marginBottom = -1;
  int16_t marginLeft = -1;
};

// The user stylesheet text for `options`.
std::string userStylesheetText(const Options& options);
// The settings of `options` that the stylesheet cannot express.
void setTextOptions(const Options& options, freeink::book::LayoutParams* params);

// One chapter (spine item). Small: a long book has hundreds.
struct ChapterInfo {
  uint32_t pages = 0;
  BookStatus status = BookStatus::Ok;
  bool laidOut = false;
  // XOReader: stepwise layout. True when only the first `pages` pages exist
  // (a suspended build); buildChapter() lays out the rest.
  bool partial = false;
  bool buildChecked = false;  // the cache files were looked at
  bool secondFile = false;    // the best pages are in the cache file with the "b" name
  bool imagesReady = false;   // every image of its pages is decoded, or it has none (prepareChapter)
  uint8_t mostFonts = 0xFF;   // less: its pages have boxes, because the memory was too small (CpFamily::setMost)
  uint8_t scanFlags = 0;      // what the chapter contains (ChapterScan), 0: not known yet
  uint32_t totalPages = 0;    // partial: an estimate of the pages of the whole chapter; else = pages
};

// What the last layoutChapter/buildChapter call did (all 0: from the cache).
struct LayoutStats {
  double layoutMs = 0;
  double extractMs = 0;        // XOReader: unzip of the chapter and its images to the cache
  double loadMs = 0;           // XOReader: reading the book data again (Options::leanMemory)
  size_t layoutHighWater = 0;  // bytes of the layout arena used at peak
  size_t bufferHighWater = 0;  // XOReader: layout buffers outside the layout arena
  size_t xmlPoolPeak = 0;      // XOReader: XML parser memory in the work block's pool
  size_t xmlHeapPeak = 0;      // XOReader: XML parser memory on the heap (when the pool was full)
  uint8_t unpackFailed = 0;    // XOReader: the step at which a file could not be unpacked (extractEntry), also when the second try worked
};

struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> gray;  // 0 = black, 255 = white
};

struct ArenaBudget {
  size_t layout = 192 * 1024;   // one chapter layout
  size_t render = 128 * 1024;   // one page read + images; shares the layout block (the larger size wins)
  size_t sheet = 128 * 1024;    // book stylesheet (XOReader rules and compound selectors)
  size_t glyph = 64 * 1024;     // glyph cache for each font face
  size_t index = 64 * 1024;     // page cache index while a chapter is read or written
};

class Reader {
 public:
  Reader();
  ~Reader();

#if !defined(ARDUINO)
  // Host: opens the EPUB file and a cache folder for it under options.cacheDir.
  bool open(const std::string& epubPath, const Options& options, std::string* error);
#endif
  // Any platform: the book and the page cache come from the caller and must
  // outlive the Reader. Call setBudget() and useFonts() first if needed.
  bool openWith(freeink::book::BookSource& source, freeink::book::CacheStorage& cache, const Options& options,
                std::string* error);
  void setBudget(const ArenaBudget& budget) { budget_ = budget; }
  // XOReader: allocates the work block now (after setBudget), so a host can
  // take it before anything else splits the heap's one large free piece
  // (CLAUDE.md pitfall 3). openWith() then keeps it. False when it does not fit.
  bool reserveWorkBlock();
  // XOReader: memory for book open, extraction and chapter layout in place
  // of the work block (CrossPoint lends its 48 KB frame buffer while it
  // shows the "Indexing" popup). The work block then serves page drawing
  // only, so it can be smaller. nullptr returns to the work block. Call only
  // with no page open (endPage first).
  // XOReader: asked before each large block (work, book, index, stylesheet)
  // is allocated; false makes openWith fail with an error instead of an
  // allocation failure (which aborts a firmware built without exceptions).
  // A host firmware checks its largest free heap piece here.
  void setAllocCheck(bool (*fits)(size_t bytes)) { allocCheck_ = fits; }
  // The host's free memory in bytes. When it is low (a book with a large
  // table of contents or stylesheet), an image decode goes without the
  // stylesheet, and a stopped layout ends instead of a pause. Not set: enough.
  void setMemoryLeft(size_t (*left)(), size_t (*largest)() = nullptr) { memoryLeft_ = left, largestPiece_ = largest; }
  void setLayoutScratch(uint8_t* mem, size_t size) {
    layoutScratch_ = mem;
    layoutScratchSize_ = mem != nullptr ? size : 0;
  }
  // Use a font family that the caller loaded (the device reads it from SD).
  void useFonts(CpFamily* family) { externalFonts_ = family; }
  // A backup font needs work that takes more memory than there is: the host makes
  // it ready and opens the book again. CpFamily::KindFont::Later.
  // The memory was too small for the fonts of all scripts: there are boxes. When the host
  // opens the book again, the memory has no holes, and there is a new try.
  bool fewFonts(size_t chapter) const { return chapter < chapters_.size() && chapters_[chapter].mostFonts != 0xFF; }
  bool panelFewFonts() const { return panelMostFonts_ != 0xFF; }
  uint32_t bookKinds() const { return bookKinds_; }  // of all chapters so far (CpFamily::usedKinds)
  bool wantsFonts() const { return family_ != nullptr && family_->fontsWanted() != 0; }
  // Renders a page into any frame target (the X4 passes use its plane formats).
  BookStatus renderPageTo(size_t chapterIndex, uint32_t pageIndex, const freeink::book::FrameTarget& target);
  // Several passes over one page (the X4's 4-level page): open the page
  // once, draw it into each target, then close it. On a page without images
  // the glyph bitmaps are read once into the free part of the work block.
  // `decode` = false: images that were never shown stay away. Then
  // missingImages() lists them, and a second beginPage() decodes them.
  bool beginPage(size_t chapterIndex, uint32_t pageIndex, bool decode = true);
  const std::vector<const freeink::book::PageImage*>& missingImages() const { return missingImages_; }
  // XOReader: which parts of the open page to draw. With AA off, images
  // still show in 4 gray levels: the page's gray passes draw images only,
  // and its B/W passes (FrameFormat::X4Sharp) draw them as the AA base.
  enum class Parts : uint8_t { All, ImagesOnly, TextOnly };
  BookStatus drawOpenPage(const freeink::book::FrameTarget& target, Parts parts = Parts::All);
  bool openPageHasImages() const;
  bool openPageGoesLeft() const;  // most of its text goes from right to left
  void endPage();
  // XOReader: the open page's glyph store use, and whether its draw list is complete.
  size_t pageStoreUsed() const { return family_ != nullptr ? family_->pageStoreUsed() : 0; }
  size_t pageStoreCap() const { return family_ != nullptr ? family_->pageStoreCap() : 0; }
  bool drawListComplete() const { return drawList_.complete; }
  // --- The panel: a small text laid out alone, drawn over a page. ---------
  // An endnote needs only its own bytes: no layout of the note file, however
  // long it is. Positions of the notes are found once per file and kept in
  // the cache. Needs setLayoutScratch() around openNote/openPanelText and
  // beginPanelPage, as layoutChapter and beginPage do. The glyphs of the
  // page under the panel stay in memory.
  struct PanelBox {
    int16_t width = 480;    // of the screen; the text is inside marginX
    int16_t height = 400;   // the most a panel page may use
    int16_t marginX = 24;
    uint16_t sizePt = 0;    // 0: the reader's size
    std::string css;        // more rules, user origin
    const Options* options = nullptr;  // other text settings than the book's (a preview); same fonts
  };
  // The note `id` in `file` (a PageLink's target and fragment; file "" is the
  // chapter's own file).
  // NotANote: the link goes to a place to read on from (a heading, a chapter,
  // the reference in the text that a back link goes to), so jump there.
  enum class NoteResult : uint8_t { Opened, NotANote, Failed };
  NoteResult openNote(size_t chapterIndex, const char* file, const char* id, const PanelBox& box, std::string* error);
  // False: the first note of this file needs its index (one pass over the file).
  bool noteFileReady(const std::string& path) const;
  int chapterIndexOf(const char* path);  // -1: none
  // The page of chapter `chapterIndex` with the element `id`; -1: unknown, -2: no page file.
  int32_t pageForAnchor(size_t chapterIndex, const char* id);
  // The place in the text, to find a page again after a change of the
  // settings: the first character of a page (UINT32_MAX: no such page), and
  // the page with a character (-1: not laid out yet).
  uint32_t pageChar(size_t chapterIndex, uint32_t page);  // Page::charStart
  // `hint`: the page that it was on. Pages with only an image can have the
  // same place; then the hint counts.
  int32_t pageForChar(size_t chapterIndex, uint32_t at, uint32_t hint = 0);
  // Any well-formed XHTML body content (a dictionary definition).
  bool openPanelText(const std::string& xhtml, const PanelBox& box, std::string* error);
  uint32_t panelPages() const { return panelPages_; }
  // Opens a panel page with its first line at y = top; then drawOpenPage()
  // and endPage(). panelBottom() is where its text ends, from the top.
  bool beginPanelPage(uint32_t page, int16_t top);
  int16_t panelBottom() const { return panelBottom_; }

  // The open page's words, in reading order, and a word's text as the book
  // has it (ligatures, small capitals and figures as plain characters).
  struct PageWord {
    int16_t x, baselineY, width;
    uint16_t sizePx;
    int16_t height = 0;        // in a vertical line: how far it goes down from its top; else 0
    uint16_t run, start;       // its first byte, in the open page
    uint16_t lastRun, end;     // after its last byte (a word can have more styles, thus more runs)
    bool hyphen;               // cut at the line end: the next word is its second part
    uint32_t from, to;         // its place in the chapter's text (Page::firstChar); from = to: none
  };
  void openPageWords(std::vector<PageWord>* out);
  std::string openPageWordText(const PageWord& word) const;
  // Appends the open page's text between two places, as in the source, with
  // one space for white space. True: its last word goes on on the next page.
  // `lines`: a new line where a paragraph starts (or a line behind a <br>),
  // also at the start of the page.
  bool openPageText(uint32_t from, uint32_t to, std::string* out, bool lines = false) const;
  static void plainText(uint32_t codepoint, std::string* out);
  // Moves both places outwards over the punctuation that touches the text
  // between them, but not over dashes: they join two words.
  void openPageWiden(uint32_t* from, uint32_t* to) const;
  uint32_t openPageEnd() const;  // the place after its last character
  void runPlaces(const freeink::book::PageTextRun& run, std::vector<std::pair<uint32_t, uint32_t>>* out) const;
  const Page& openPageData() const { return openPage_; }
  // Hides the open page's text lines that are not completely between `from`
  // and `to`, whole lines with their superscripts: a panel over the rest of
  // the page cuts no line in half.
  void hideLinesOutside(int16_t from, int16_t to);
  // Where the panel goes: at the bottom, or at the top when the mark (the
  // link or the word it is about) is in the bottom half. The panel never
  // covers the mark.
  struct PanelPlace {
    static constexpr int16_t kGap = 14;  // between the rule and the text
    bool atTop = false;
    int16_t areaTop = 0, areaBottom = 0;
    int16_t maxHeight = 0;  // of the text: PanelBox::height
    int16_t height = 0;     // of the text now: maxHeight, or less for one short page
    int16_t textTop() const { return atTop ? areaTop : static_cast<int16_t>(areaBottom - height); }
    // The panel covers [0, edge) at the top or [edge, end) at the bottom; the rule is at its edge.
    int16_t edge() const { return static_cast<int16_t>(atTop ? areaTop + height + kGap : areaBottom - height - kGap); }
  };
  static PanelPlace placePanel(int16_t markTop, int16_t markBottom, int16_t areaTop, int16_t areaBottom,
                               int16_t maxHeight);
  // Makes well-formed XHTML for openPanelText from a dictionary definition:
  // known tags stay (mismatched ones are closed), other tags and all
  // attributes go, plain text keeps its line breaks.
  static std::string cleanMarkup(const std::string& text, bool html);
  // Keeps the glyphs of the last pages for the next start (lean set-up).
  // layoutChapter does this too, before it uses their memory.
  void savePageGlyphs();
  size_t layoutArenaHighWater() const { return layoutArena_.highWater(); }
  size_t sheetArenaHighWater() const { return sheetArena_.highWater(); }
  size_t sheetBytes() const { return sheetBuf_.size(); }
  size_t indexArenaHighWater() const { return indexArena_.highWater(); }

  // The index of the book: its title is "" while the book data is released (Options::leanMemory).
  const BookIndex& book() const { return book_; }
  std::string chapterHref(size_t index);  // its file in the book, "" when it is missing
  size_t chapterCount() const { return chapters_.size(); }
  const ChapterInfo& chapter(size_t index) const { return chapters_[index]; }
  // The pages that exist, without a look at the card.
  uint32_t pagesOf(size_t index) const { return index < chapters_.size() && chapters_[index].laidOut ? chapters_[index].pages : 0; }
  const LayoutStats& layoutStats() const { return stats_; }
  // Lays out the chapter into the page cache if it is not there yet.
  const ChapterInfo& layoutChapter(size_t index);
  // XOReader: lays out chapter `index` in steps of one page into a second
  // cache file. After at least `untilPages` pages it asks `stop()` after each
  // step; when stop() returns true it saves the pages so far as a partial
  // chapter (if that is more than before) and returns. It also returns when
  // the chapter is complete. `stop` may be empty (never stop).
  const ChapterInfo& buildChapter(size_t index, uint32_t untilPages, const std::function<bool()>& stop);
  // Looks for the chapter's cache file, without a layout: `pages` and
  // `partial` are then as in the file (0 pages, not laidOut: there is none).
  const ChapterInfo& findChapter(size_t index);
  // As buildChapter: stops `morePages` pages after the page with the element
  // `id` (the whole chapter when it has no such element).
  const ChapterInfo& buildToAnchor(size_t index, const char* id, uint32_t morePages);
  // The same for the page with character `at` of the chapter's text.
  const ChapterInfo& buildToChar(size_t index, uint32_t at, uint32_t morePages);
  // A layout that the host can give up at any moment (a button press, a time
  // limit): the function is asked between pages and while files are unzipped,
  // scanned and decoded. Then interrupted() is true, and the chapter keeps
  // the pages it had or the new ones, whichever are more. Empty: never.
  // A stopped layout is paused when the storage can keep its memory
  // (CacheStorage::swapOut): the next call for the chapter goes on from there,
  // and the pages so far can be drawn. The book data and the font tables stay
  // in memory (about 55 KB) until the chapter is complete, or until
  // dropPaused(), which keeps the pages so far as a partial chapter. A layout
  // of another chapter, a note, a text panel and an image decode drop it too.
  void dropPaused();
  bool paused() const { return build_ != nullptr; }
  void setInterrupt(std::function<bool()> ask) { interrupt_ = std::move(ask); }
  bool interrupted() const { return interrupted_; }
  // The pages of the layout that runs now (for the interrupt function).
  uint32_t buildingPages() const { return buildingPages_; }

  // Deletes the page files of other settings than the present ones: after a
  // change they only fill the card. It takes about 70 ms for each chapter on the
  // X4, so it is work for the background: `stop` is asked before each one, and
  // the next call goes on. True: nothing is left to do.
  bool removeOldPages(const std::function<bool()>& stop);

  // --- Preparation: chapters laid out before the reader needs them. -------
  // beginPrepare(), then prepareChapter() for each chapter, then
  // endPrepare(). The book data and the font tables stay in memory from the
  // first chapter to endPrepare(): draw no page in between. prepareChapter()
  // lays the whole chapter out and decodes the images of its pages; it needs
  // setLayoutScratch() around it, as layoutChapter() does. Stopped: call it
  // again later, it goes on with what is missing. images = false: only the
  // text, so that all chapters of a book can be read before the images.
  enum class Prepared : uint8_t { Done, Stopped, Failed };
  void beginPrepare() { preparing_ = true; }
  Prepared prepareChapter(size_t index, const std::function<bool()>& stop, bool images = true);
  void endPrepare();
  bool prepared(size_t index) const { return textPrepared(index) && chapters_[index].imagesReady; }
  bool textPrepared(size_t index) const {
    const ChapterInfo& c = chapters_[index];
    return c.laidOut && (!c.partial || c.status != BookStatus::Ok);  // a failed one: no second try
  }
  // Chapters of which nobody knows that their text and images are prepared. Reads no file.
  size_t unpreparedChapters() const {
    size_t n = 0;
    for (size_t i = 0; i < chapters_.size(); ++i) n += !readyBit(i);
    return n;
  }
  // True when layoutChapter(index) needs no layout: done, or a cache file exists.
  bool chapterReady(size_t index) {
    const ChapterInfo& c = chapters_[index];
    return c.laidOut || store_->exists(cacheName(index, false).c_str()) || store_->exists(cacheName(index, true).c_str());
  }

  // Calls `visit` for each page of the chapter, from the page cache.
  bool forEachPage(size_t chapterIndex, const std::function<bool(const Page&)>& visit);
  // Renders a page in the X4's 4 gray levels (aa4: B/W pass + gray pass).
  bool renderPage(size_t chapterIndex, uint32_t pageIndex, Image* out);

  uint32_t cssRules() const { return sheet_.ruleCount; }
  const std::string& userCss() const { return userCss_; }
  uint32_t cssSheets() const { return cssSheets_; }
  uint32_t cssSkipped() const { return cssSkipped_; }
  size_t bookBytes() const { return bookBytes_; }
  size_t renderArenaHighWater() const { return renderArena_.highWater(); }
  const ArenaBudget& budget() const { return budget_; }
  const Options& options() const { return options_; }
  const std::string& fontDescription() const { return fontDescription_; }
  const CpFamily* cpfont() const { return family_; }
  // Width of UTF-8 text at a size and style, with kerning, in pixels.
  int measure(const std::string& text, uint16_t sizePx, uint8_t styleFlags);
  const freeink::book::LayoutParams& params() const { return params_; }

 private:
  bool loadFonts(std::string* error);
  // The book data and the stylesheet: loadBook reads them, releaseBook frees
  // them (Options::leanMemory).
  bool loadBook(std::string* error, bool withSheet = true);
  void releaseBook();
  void endLean();  // the book data and the font tables of a layout go
  bool bookLoaded_ = false;
  size_t bookBytes_ = 0;  // of the book data
  size_t sheetNeed_ = 0;  // the measured size of the stylesheet block
  std::string language_;  // a copy: LayoutParams::language must outlive the book data
  std::string cacheName(size_t index, bool second) const;
  LayoutStats stats_;

  // XOReader: compressed chapters and images are extracted to the cache once
  // (as CrossPoint does for chapters); ZipEntryReader then reads the copy,
  // with no 43 KB inflate state.
  // During a lean layout, small reads of unzipped files (the XML parser asks
  // for 512 bytes at a time) come from a 2 KB piece: fewer SD accesses.
  struct ReadAhead {
    static constexpr uint32_t kSize = 2048;
    std::unique_ptr<uint8_t[]> data;
    const void* owner = nullptr;
    uint32_t at = 0, length = 0;
  };
  ReadAhead ahead_;
  // The interrupt: asked at most until it says yes, then every read of the
  // book and its unzipped files fails while guardReads_ is on. So each scan,
  // unzip and decode ends soon, and its result is thrown away.
  std::function<bool()> interrupt_;
  bool interrupted_ = false;
  uint32_t buildingPages_ = 0;
  bool guardReads_ = false;
  bool readFailed_ = false;  // a stop or an error of the card: to a decoder it looks like a cut file
  bool preparing_ = false;
  bool leanFonts_ = false;     // the font tables for a layout are loaded
  void loadHyphenation();
  uint32_t wantAnchor_ = 0;    // buildToAnchor: the id's hash
  uint32_t wantChar_ = UINT32_MAX;  // buildToChar
  uint32_t wantMorePages_ = 0;
  bool pollInterrupt() {
    if (!interrupted_ && interrupt_ && interrupt_()) interrupted_ = true;
    return interrupted_;
  }
  struct GuardedSource : public freeink::book::BookSource {
    Reader* reader = nullptr;
    freeink::book::BookSource* source = nullptr;
    int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
      const int32_t n = reader->guardReads_ && reader->pollInterrupt() ? -1 : source->readAt(offset, dst, len);
      if (n <= 0 && len > 0) reader->readFailed_ = true;
      return n;
    }
    uint64_t size() const override { return source->size(); }
  };
  GuardedSource guarded_;
  Prepared prepareImages(size_t index);
  // The layout of one chapter, running or paused.
  struct Build;
  std::unique_ptr<Build> build_;
  bool startBuild(size_t index);   // false: interrupted, or failed (the chapter's status)
  void runBuild(uint32_t untilPages, const std::function<bool()>& stop);
  void finishBuild(BookStatus status, bool stopped);
  bool pauseBuild();
  bool resumeBuild();
  void dropBuild();                // paused: keeps its pages as a partial chapter
  void estimatePages(ChapterInfo& info) const;
  // ready.bin in the cache folder: a bit for each prepared chapter, so that
  // the next start does not look for images on every page again.
  std::vector<uint8_t> readyBits_;
  uint32_t bookKinds_ = 0;  // of letters in all chapters so far (kinds.bin)
  bool kindsChanged_ = false;
  uint8_t keptAsked_ = 0;   // in kinds.bin
  void addBookKinds(uint32_t kinds);
  void saveBookKinds();
  bool readyChanged_ = false;
  void loadGenerations();
  void addGeneration(uint32_t generation);
  void saveGenerations();
  std::vector<uint32_t> generations_;  // gens.bin
  size_t oldPagesAt_ = 0;              // removeOldPages: the next chapter
  void loadReadyFile();
  void saveReadyFile();
  void setReadyBit(size_t i) {
    if (i / 8 >= readyBits_.size() || readyBit(i)) return;
    readyBits_[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
    readyChanged_ = true;
  }
  bool readyBit(size_t i) const { return i / 8 < readyBits_.size() && (readyBits_[i / 8] >> (i % 8) & 1) != 0; }
  class CacheFileSource : public freeink::book::BookSource {
   public:
    freeink::book::CacheStorage* store = nullptr;
    ReadAhead* ahead = nullptr;
    Reader* reader = nullptr;
    std::string name;
    uint64_t bytes = 0;
    int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
      const int32_t n = readBytes(offset, dst, len);
      if (n <= 0 && len > 0) reader->readFailed_ = true;
      return n;
    }
    int32_t readBytes(uint64_t offset, void* dst, uint32_t len) {
      if (reader->guardReads_ && reader->pollInterrupt()) return -1;
      const uint32_t at = static_cast<uint32_t>(offset);
      if (ahead == nullptr || !ahead->data || len >= ReadAhead::kSize) return store->readAt(name.c_str(), at, dst, len);
      if (ahead->owner != this || at < ahead->at || at + len > ahead->at + ahead->length) {
        const int32_t n = store->readAt(name.c_str(), at, ahead->data.get(), ReadAhead::kSize);
        ahead->owner = n > 0 ? this : nullptr;
        if (n <= 0) return n;
        ahead->at = at;
        ahead->length = static_cast<uint32_t>(n);
      }
      const uint32_t n = std::min(len, ahead->length);  // less at the end of the file
      memcpy(dst, ahead->data.get() + (at - ahead->at), n);
      return static_cast<int32_t>(n);
    }
    uint64_t size() const override { return bytes; }
  };
  struct Extracted {
    uint32_t offset;  // the entry's local header offset: its key
    bool ok;          // a complete copy exists
  };
  std::vector<Extracted> extracted_;
  CacheFileSource extractSources_[8];
  uint8_t nextSource_ = 0;
  bool extracting_ = false;
  void extractName(const freeink::book::ZipEntry& entry, char* out, size_t cap) const;
  bool isExtracted(const freeink::book::ZipEntry& entry);
  bool extractEntry(const freeink::book::ZipEntry& entry, freeink::book::ChapterScan* scan = nullptr);
  void extractChapterFiles(ChapterInfo& info, const char* href, const freeink::book::ZipEntry& entry);
  struct PanelSource;
  void noteIndexName(const char* path, char* out, size_t cap) const;
  bool ensureNoteIndex(const freeink::book::ZipEntry& entry, const char* index);
  NoteResult findNote(const freeink::book::ZipEntry& entry, const char* index, const char* id, uint32_t* from,
                      uint32_t* to);
  bool layoutPanel(PanelSource& source, const char* href, bool bookStyle, const PanelBox& box, std::string* error);
  bool layoutPanelOnce(PanelSource& source, const char* href, bool bookStyle, const PanelBox& box, std::string* error, bool* memory);
  uint8_t panelMostFonts_ = 0xFF;
  static constexpr uint32_t kPanelGeneration = 0x504E4C31;
  uint32_t panelPages_ = 0;
  int16_t panelBottom_ = 0;
  bool panelRead_ = false;  // openPage reads the panel's file
  // The font caches of the last layout and the glyphs of the last pages, in
  // the cache folder (lean set-up).
  void loadLayoutFonts();
  void saveLayoutFonts();
  void endLayoutFonts();  // saves them, then frees the font tables of a layout
  static freeink::book::BookSource* redirectEntry(const freeink::book::ZipEntry& entry, void* user);
  bool openPage(size_t chapterIndex, uint32_t pageIndex, Page* page, size_t* mark);
  BookStatus openChapterFile(freeink::book::PageCacheReader& pages, size_t index);

  Options options_;
  ArenaBudget budget_;
  std::vector<uint8_t> layoutBuf_;
  MemBlock sheetBuf_, indexBuf_;
  uint8_t indexSmall_[64];  // leanMemory: the lazy index reader keeps only a file name
  Page openPage_{};
  std::vector<const freeink::book::PageImage*> missingImages_;
  size_t openMark_ = 0;
  bool (*allocCheck_)(size_t) = nullptr;
  size_t (*memoryLeft_)() = nullptr;
  size_t (*largestPiece_)() = nullptr;
  MemBlock pageBuf_;  // the open page's data, when it does not fit in the front of the work block
  bool memoryBelow(size_t bytes) const { return memoryLeft_ != nullptr && memoryLeft_() < bytes; }
  // The PNG decoder takes about 45 KB of heap next to the lent block.
  static constexpr size_t kDecodeMemory = 72 * 1024;
  static constexpr size_t kStepMemory = 26 * 1024;
  // A chapter can have more scripts than fonts fit: with less memory than this, the backup
  // fonts close between two pieces of the text. The next letters open those that they need.
  static void restBetween(void* reader) {
    auto* r = static_cast<Reader*>(reader);
    if (r->memoryBelow(kStepMemory)) r->family_->rest();
  }
  static constexpr size_t kRestMemory = 80 * 1024;  // with less, a layout starts with only the font of the text
  // What must stay free next to a paused layout, for the page and the screens.
  static constexpr size_t kLargePageMemory = 24 * 1024;  // left after a page block of more than 12 KB
  static constexpr size_t kPauseMemory = 24 * 1024;
  void releaseSheet();          // until the next loadBook() that needs it
  bool sheetReleased_ = false;
  struct SheetCount {
    uint32_t rules = 0, compounds = 0, refs = 0, declBytes = 0;
    size_t bookBytes = 0, userBytes = 0;
  };
  SheetCount sheetCount_;
  void addBookSheets(freeink::book::CssStylesheetBuilder& b, bool count);
  size_t countSheet();
  // css.bin in the cache folder: the book's stylesheet as it is in memory, so
  // that the CSS files are parsed once. loadSheet allocates its block.
  struct SheetFile;
  SheetFile sheetFile() const;
  bool loadSheet();
  void saveSheet();
  bool fits(size_t bytes) const { return allocCheck_ == nullptr || allocCheck_(bytes); }
  uint8_t* layoutScratch_ = nullptr;
  size_t xmlPoolSize_ = 0;
  // Page index read from the file per lookup (no tables in the index block).
  bool lazyIndex() const { return layoutScratch_ != nullptr || options_.leanMemory; }
  // The layout engine's buffers, when they are not in the lent block.
  static size_t layoutBufferReserve() { return freeink::book::ChapterLayoutSession::bufferBytes(); }
  size_t layoutScratchSize_ = 0;
  void initLayoutArena();
  // The part of the work block for page data, images and the draw list
  // (all of it unless Options::keptGlyphStore keeps the end for glyphs).
  size_t workFront() const;
  void initRenderArena(bool whole);
  bool pageOpen_ = false;
  freeink::book::DrawList drawList_{};  // the open page's text, recorded in its first pass
  // Images: each one decoded once into a 2-bit level file in the page cache.
  static void imageLevelsName(const freeink::book::PageImage& image, char* out, size_t cap);
  bool imageLevelsReady(const freeink::book::PageImage& image);
  bool ensureImageLevels(const freeink::book::PageImage& image);
  void drawImageLevels(const freeink::book::PageImage& image, const freeink::book::FrameTarget& target);
  freeink::book::Arena layoutArena_, renderArena_, sheetArena_, indexArena_;

#if !defined(ARDUINO)
  HostFileSource hostSource_;
  HostCacheStorage hostCache_;
#endif
  freeink::book::BookSource* src_ = nullptr;
  freeink::book::CacheStorage* store_ = nullptr;
  BookIndex book_;
  freeink::book::CssStylesheet sheet_;
  freeink::book::CssStylesheet userSheet_;
  std::string userCss_;
  uint32_t cssSheets_ = 0;
  uint32_t cssSkipped_ = 0;
  freeink::book::Hyphenator hyphenator_;
  freeink::book::LayoutParams params_;
  uint32_t generation_ = 0;

  freeink::font::FontChain fonts_;
  std::unique_ptr<CpFamily> cpfont_;
  CpFamily* externalFonts_ = nullptr;
  CpFamily* family_ = nullptr;  // the family in use
  std::string fontDescription_;
  uint32_t fontPrint_ = 0;

  std::vector<ChapterInfo> chapters_;
};

}  // namespace xo
