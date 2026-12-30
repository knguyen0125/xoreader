#pragma once

// FreeInk SDK — streaming chapter layout for FreeInkBook (Phase 2).
//
// Turns one spine item's XHTML into paginated text without ever building a
// DOM: SAX events feed a block-flow state machine that accumulates one
// paragraph at a time, breaks lines with libunibreak (UAX #14 — including
// CJK break opportunities), and assembles pages. Memory is O(paragraph +
// page): fixed paragraph buffers plus per-page run copies that are released
// after each PageSink callback. Chapter size never changes the footprint.
//
// Phase 2 scope: block flow (p, headings, blockquote, li, br, hr), bold and
// italic runs, per-block font sizes (headings render larger — pages mix
// sizes), left alignment, greedy breaking. Justification, hyphenation,
// kerning, images, and CSS arrive in Phase 4 per the design doc.

#include "text/FineMetrics.h"
#include "text/MonoBlock.h"
#include <stdint.h>

#include "BookArena.h"
#include "BookFont.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "css/Css.h"
#include "epub/XmlSax.h"
#include "epub/ZipCatalog.h"
#include "text/Hyphenator.h"

namespace freeink {
namespace book {

// XOReader: what a chapter contains, found in one pass over its bytes, so
// that layout skips the pre-passes a chapter does not need. A wrong "yes"
// only costs a pre-pass.
struct ChapterScan {
  static constexpr uint8_t kKnown = 0x80;   // the whole chapter was scanned
  static constexpr uint8_t kImages = 0x01;  // <img, <image, <svg:image
  static constexpr uint8_t kTables = 0x02;  // <table
  uint8_t flags = 0;
  void feed(const char* data, uint32_t len);

 private:
  char c1_ = 0, c2_ = 0;   // the last two bytes
  uint8_t matched_ = 0;    // of "<table"
};

struct LayoutParams {
  int16_t pageWidth = 800;
  int16_t pageHeight = 480;
  int16_t marginLeft = 24;
  int16_t marginRight = 24;
  int16_t marginTop = 20;
  int16_t marginBottom = 20;
  uint16_t baseSizePx = 16;      // the reader's chosen body size
  const char* language = "en";   // BCP 47, for UAX #14 tailoring
  BookFont* font = nullptr;
  // XOReader: optional 1/16 px advances and kerning (text/FineMetrics.h).
  FineMetrics* fine = nullptr;

  // Typography (Phase 4).
  uint16_t lineSpacingPct = 100;                 // line height multiplier (CrossPoint parity)
  uint16_t paragraphSpacingPct = 100;            // scales block margins (0 = compact)
  TextAlign defaultAlign = TextAlign::Start;     // body alignment when CSS is silent
  uint8_t orphanLines = 2;                       // min paragraph lines at a page bottom
  uint8_t widowLines = 2;                        // min paragraph lines carried over
  bool embeddedStyles = true;                    // honor chapter <style> blocks
  bool focusReading = false;                     // bold each word's first ~45% (fixation aid)
  const CssStylesheet* stylesheet = nullptr;     // book CSS (optional)
  const CssStylesheet* userStylesheet = nullptr; // reader settings as CSS (optional, XOReader)
  bool repeatTableHeader = true;                 // XOReader: repeat <thead> rows on continued pages
  uint8_t chapterFlags = 0;                      // XOReader: ChapterScan::flags of this chapter; 0: layout scans it
  const Hyphenator* hyphenator = nullptr;        // soft hyphenation (optional)

  // XOReader: reader settings that no stylesheet can express. The defaults
  // change nothing.
  bool evenLines = true;         // XOReader: choose the line breaks of a justified paragraph together
  // XOReader: vertical lines, for Chinese and Japanese books (text/Vertical.h).
  // ByBook: when the CSS of the chapter asks for them.
  enum class Vertical : uint8_t { ByBook, On, Off };
  Vertical vertical = Vertical::ByBook;
  bool dropCaps = true;          // false: a ::first-letter drop cap is an ordinary letter
  bool smallCaps = true;         // false: small caps show as the letters of the book's text
  bool oldstyleFigures = true;   // false: figures as high as capitals, also where the CSS asks for old-style ones
  bool ligatures = true;         // false: no ff, fi, fl (Arabic keeps its required ones)
  enum class Images : uint8_t { Show, AltText, None };
  Images images = Images::Show;  // AltText: the image's description in its place
  uint8_t wordSpacingPct = 100;  // width of a space
  int8_t trackingPct = 0;        // added after each character except a space, in % of the size, on top of the CSS
  // First-line indent of a <p> in % of its font size; -1: the book's. A
  // paragraph for which the book itself sets 0 (after a heading, in verse)
  // keeps it, and so do centered and right-aligned ones.
  int16_t indentPct = -1;
  // The smallest gap after a <p>, in % of its line height; the book's larger margin wins.
  uint8_t paragraphGapPct = 0;
};

// One horizontal run of same-styled text. `text` points into layout scratch
// and is valid only while the owning PageSink::onPage() call runs.
// XOReader: a run's styleFlags bit for `visibility: hidden` text: it keeps
// its space, but the renderer draws nothing.
constexpr uint8_t kStyleInvisible = 1u << 7;
// XOReader: a run with a line through it (in the layout, the bit has another meaning).
constexpr uint8_t kStyleLineThrough = 1u << 6;

#if !defined(ARDUINO)
// XOReader, host only (sim/headless/xo_check.cpp): what the layout wants for
// each line, to compare with the finished page.
struct LineIntent {
  uint32_t place;     // of its first character in the chapter's text
  uint32_t end;       // after its last character
  int32_t width;      // from the start of the line to the edge
  int32_t leftover;   // of the width, before the gaps get wider
  uint32_t gaps;
  bool justified;     // the paragraph's alignment
  bool last;          // of the paragraph, or before a <br>
  bool bidi;          // some text stands from right to left
  bool rtl;           // the line starts at the right
  int32_t left;       // where the line can start, without the indent
};
extern void (*lineProbe)(const LineIntent& line);
#endif

struct PageTextRun {
  const char* text;
  uint16_t len;        // bytes of UTF-8
  int16_t x;
  int16_t baselineY;
  uint16_t sizePx;     // resolved size — headings differ from body
  uint8_t styleFlags;  // StyleFlags bits
  int8_t letterSpacingQ = 0;  // XOReader: extra space after each character, in 1/4 px
  // XOReader: the place of the first character, from Page::firstChar; the
  // others follow it one by one. kNoPlace: the repeated header of a table.
  // When it has a place, the bytes after the text say where the
  // source has more characters than the run (collapsed white space, U+2060):
  // text[len] = count, then for each a pair: the character of the run before
  // which they are, in reading order, and how many. 0: that character is
  // not in the source (a list marker, the hyphen of a cut word).
  static constexpr uint16_t kNoPlace = 0xFFFF;
  uint16_t place = kNoPlace;
  // XOReader: the run's kerning, stored in the page file so that drawing
  // needs no kerning tables: pairs of bytes (codepoints to skip, kerning
  // before the next one as int8 in 1/16 px). nullptr: ask the font.
  const uint8_t* kerns = nullptr;
  uint16_t kernCount = 0;
  // XOReader: a paragraph starts here, or a line behind a <br>: a clipping has a new line.
  bool startsLine = false;
  // The underline or line-through goes on over the gap to the next run.
  bool lineGoesOn : 1;
  // Hebrew and Arabic: the first character stands at the right end, and the
  // pen moves to the left. `x` is the left end, as in other runs, and the text
  // is in reading order. Brackets are drawn mirrored (bidi::mirror).
  // One byte with lineGoesOn: a page has up to 304 runs.
  bool rtl : 1;
  uint8_t emphasis : 5;  // marks beside the letters (text/Emphasis.h); 0: none
  bool combine : 1;      // in a vertical line: all letters stand in the space of one (text-combine-upright)
};

// One placed image. `href` is the container path of the image entry,
// arena-owned with the same lifetime as the page's text.
struct PageImage {
  const char* href;
  int16_t x;
  int16_t y;        // top edge
  uint16_t width;   // placement size (aspect-preserving, never upscaled)
  uint16_t height;
};

// A tappable link region (an <a href> on this page). `target` is the
// resolved container path ("" = same chapter); `fragment` the anchor id.
struct PageLink {
  const char* target;
  const char* fragment;
  int16_t x;
  int16_t y;
  uint16_t width;
  uint16_t height;
};

struct Page {
  const PageTextRun* runs;
  uint16_t runCount;
  const PageImage* images;
  uint16_t imageCount;
  const PageLink* links;
  uint16_t linkCount;
  uint32_t pageIndex;  // 0-based within the chapter
  // XOReader: places in the chapter's text are source positions: the
  // characters of the XHTML body before them, with all white space, without
  // <style>, <script> and <rp>. No setting changes them, and they are the
  // ones of CrossPoint and of its KOReader XPaths.
  // charStart: the end of the text on the pages before, so that every place
  // is on the last page whose charStart is not after it. firstChar: the
  // first character on this page.
  uint32_t charStart;
  uint32_t firstChar;
  // XOReader: the lines of this page go from the top to the bottom, the first one
  // at the right. The runs have their places on a page that lies on its side: its
  // x goes down the page, its y to the left. Images and links have the places on
  // the page itself.
  bool vertical = false;
};

class PageSink {
 public:
  virtual ~PageSink() = default;
  // Called for every id="" anchor as layout passes it (chapter character
  // offset) — the substrate for footnote/internal-link jumps.
  virtual void onAnchor(uint32_t idHash, uint32_t charStart) {
    (void)idHash;
    (void)charStart;
  }
  // Called once per completed page, in order. Return false to stop layout
  // early (e.g. only the first pages are needed). Page data must be consumed
  // or copied before returning.
  virtual bool onPage(const Page& page) = 0;
};

class ChapterLayout {
 public:
  // Streams `entry` (an XHTML content document) through layout, delivering
  // pages to `sink`. `zip` and `chapterHref` (the entry's own container
  // path) let img elements resolve and probe their targets. All working
  // memory comes from `scratch` and is released before returning.
  // `pageCountOut` (optional) receives the number of pages delivered.
  //
  // `parseScratch` (optional) splits the working set into two arenas: the
  // parse-side allocations (inflate window + decompressor + XML chunks —
  // ~50 KB for a deflated entry) come from it instead of `scratch`, so
  // neither arena needs to be a single ~100 KB block. On fragmented
  // PSRAM-less heaps two ~50 KB blocks fit where one large one cannot.
  // When null, everything comes from `scratch` (the classic behavior).
  // XOReader: calls `fn` once for each image the chapter refers to (the
  // hash of its resolved container path, as ZipCatalog::findByHash takes).
  static uint8_t scanChapter(BookSource& chapterSource, const ZipEntry& entry, Arena& scratch);
  static BookStatus collectImages(BookSource& chapterSource, const ZipEntry& entry,
                                  const char* chapterHref, Arena& scratch,
                                  void (*fn)(uint32_t hrefHash, void* user), void* user);

  static BookStatus layout(BookSource& source, const ZipCatalog& zip, const ZipEntry& entry,
                           const char* chapterHref, const LayoutParams& params, Arena& scratch,
                           PageSink& sink, uint32_t* pageCountOut = nullptr,
                           uint32_t* totalCharsOut = nullptr, Arena* parseScratch = nullptr);

  // Plain-text (.txt) layout: the whole file is one chapter, paragraphs
  // split on blank lines, single newlines flow as spaces. Justification,
  // hyphenation, caching, and character anchors all apply identically —
  // feed the same PageCacheWriter/Reader as an EPUB chapter (spine 0).
  // UTF-8 assumed; a leading BOM is skipped.
  static BookStatus layoutPlainText(BookSource& source, const LayoutParams& params,
                                    Arena& scratch, PageSink& sink,
                                    uint32_t* pageCountOut = nullptr,
                                    uint32_t* totalCharsOut = nullptr);
};

// Resumable chapter layout — the incremental-build primitive. Where
// ChapterLayout::layout() runs to completion in one call, a session lays out
// a few pages at a time so a giant single-spine chapter can show its first
// page immediately and finish behind the reader:
//
//   ChapterLayoutSession s;
//   s.begin(bookSource, &zip, chapterSource, entry, href, params, scratch,
//           sink, &parseArena);
//   while (!s.done()) { s.step(4); /* render, handle input, ... */ }
//
// `chapterSource` may differ from `bookSource`: extract a deflated chapter to
// plain storage once and hand it in as a stored entry — the resident parse
// state then shrinks from ~46 KB (inflate window + decompressor) to ~8 KB,
// which is what makes holding a session open WHILE rendering pages viable on
// PSRAM-less hosts. Image probes always use `bookSource` + `zip`.
//
// Both arenas must stay valid (and must not be reset) for the session's
// lifetime. The session does not release its arena marks — the owner resets
// the arenas after abort()/completion.
class ChapterLayoutSession {
 public:
  static constexpr uint32_t kParkedBlocks = 6;  // see abandon()

  ChapterLayoutSession() = default;
  ~ChapterLayoutSession() { abort(); }
  ChapterLayoutSession(const ChapterLayoutSession&) = delete;
  ChapterLayoutSession& operator=(const ChapterLayoutSession&) = delete;

  // Runs the image pre-scan (cheap on a stored chapterSource) and opens the
  // parse. `zip` may be null for containerless input.
  //
  // `prescanScratch` (optional): the pre-scan probes image targets in the
  // BOOK container, which needs a transient inflate stream (~46 KB) even
  // when the chapter itself is stored. A resident session should pass a
  // TEMPORARY large arena here (freed right after begin() returns) and keep
  // `parseScratch` at the small stored-entry size (~12 KB) — otherwise the
  // parse arena must be sized for the probe peak for its whole lifetime.
  BookStatus begin(BookSource& bookSource, const ZipCatalog* zip, BookSource& chapterSource,
                   const ZipEntry& entry, const char* chapterHref, const LayoutParams& params,
                   Arena& scratch, PageSink& sink, Arena* parseScratch = nullptr,
                   Arena* prescanScratch = nullptr, Arena* bufferScratch = nullptr);
  static size_t bufferBytes();  // XOReader: what `bufferScratch` needs
  // XOReader: `bufferScratch` (optional) holds the layout engine's fixed
  // buffers (paragraph text, spans, runs, lines, page arena: about 25 KB in
  // the small profile) in place of `scratch`. A host that lays out in a
  // borrowed block passes its idle drawing block here.

  // Feeds the parse until at least `minNewPages` more pages were delivered to
  // the sink or the chapter ends (granularity is one input chunk, so it can
  // overshoot by a page). On the final step the layout tail is flushed and
  // done() becomes true. Returns Ok on progress, or the failure status.
  // `between` runs before each piece of the text (512 B): nothing in the layout points to a
  // font there, so the host can close fonts when memory is short.
  BookStatus step(uint32_t minNewPages, void (*between)(void*) = nullptr, void* ctx = nullptr);

  bool done() const { return state_ == State::Done; }
  bool active() const { return state_ == State::Parsing; }
  uint32_t pagesEmitted() const;
  // Valid once done(): total extracted characters (progress denominator).
  uint32_t totalChars() const;
  // Input-side progress for estimated-total-pages: bytes fed / entry size.
  uint64_t bytesConsumed() const { return sax_.bytesConsumed(); }
  uint64_t bytesTotal() const { return bytesTotal_; }

  // Tears down the parse (safe in any state). The owner resets the arenas.
  void abort();

  // XOReader: a pause. The owner calls park(), copies the memory of the
  // arenas and the XML pool away, and uses it for something else. Then either
  // the same bytes come back to the same address and it calls unpark(), or it
  // calls abandon(), which reads nothing of that memory.
  void park();
  void unpark();
  void abandon();

 private:
  enum class State : uint8_t { Idle, Parsing, Done, Failed };

  class CountingSink;  // forwards to the caller sink, counting pages

  XmlSaxSession sax_;
  void* engine_ = nullptr;        // LayoutEngine, placement-new'd in the arena
  void* countingSink_ = nullptr;  // CountingSink, placement-new'd in the arena
  uint64_t bytesTotal_ = 0;
  State state_ = State::Idle;
  void* parkedHeap_[kParkedBlocks] = {};  // the engine's own heap blocks, while parked
};

}  // namespace book
}  // namespace freeink
