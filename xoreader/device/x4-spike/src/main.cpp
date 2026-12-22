// XOReader X4 spike: measures the XOReader engine on the Xteink X4.
//
// At boot it opens /xo/book.epub (or the first .epub in /xo) with the fonts
// in /xo/fonts, lays out every chapter into a page cache in /xo/cache, and
// logs heap, memory-block peaks and times over USB serial (115200). Then it
// shows the first page in 4 gray levels. Buttons: Down or Right = next page,
// Up or Left = previous page, Confirm = log heap and font cache now.
//
// Not a reader: no menus, no settings, no sleep. See README.md.

#include <Arduino.h>
#include <BoardConfig.h>
#include <EInkDisplay.h>
#include <InputManager.h>
#include <SDCardManager.h>
#include <SPI.h>
#include <XteinkDetect.h>
#include <esp_heap_caps.h>

#include <memory>
#include <new>
#include <string>
#include <vector>

#include "reader.h"

namespace {

using freeink::book::BookStatus;
using freeink::book::FrameFormat;
using freeink::book::FrameRotation;
using freeink::book::FrameTarget;

EInkDisplay display(8, 10, 21, 4, 5, 6);  // X4 pins; begin() uses BoardConfig::ACTIVE
InputManager input;

void logHeap(const char* where) {
  Serial.printf("[MEM] %-24s free %6u  min %6u  largest %6u\n", where,
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

// --- SD card storage --------------------------------------------------------

class SdBookSource : public freeink::book::BookSource {
 public:
  bool open(const char* path) {
    file_ = SdMan.open(path, O_RDONLY);
    if (file_) file_.contiguousRange(nullptr, nullptr);  // fast seeks when stored in one piece
    return static_cast<bool>(file_);
  }
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
    if (!file_.seekSet(offset)) return -1;
    return file_.read(static_cast<uint8_t*>(dst), len);
  }
  uint64_t size() const override { return const_cast<FsFile&>(file_).fileSize(); }

 private:
  FsFile file_;
};

class SdFontFile : public xo::FontFileSource {
 public:
  explicit SdFontFile(FsFile file) : file_(std::move(file)) {
    // On FAT32, a backward seek follows the cluster chain from the start of
    // the file (about 1,000 clusters in a 34 MB CJK font). When the file is
    // stored in one piece, contiguousRange() marks it, and SdFat then seeks
    // with one calculation.
    contiguous_ = file_.contiguousRange(nullptr, nullptr);
  }
  bool contiguous() const { return contiguous_; }
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    if (!file_.seekSet(offset)) return -1;
    return file_.read(static_cast<uint8_t*>(dst), len);
  }
  uint32_t size() const override { return static_cast<uint32_t>(const_cast<FsFile&>(file_).fileSize()); }

 private:
  FsFile file_;
  bool contiguous_ = false;
};

// Page cache files in one folder. One file is written at a time.
class SdCacheStorage : public freeink::book::CacheStorage {
 public:
  bool init(const char* dir) {
    dir_ = dir;
    return SdMan.ensureDirectoryExists(dir);
  }
  bool exists(const char* name) override { return SdMan.exists(path(name).c_str()); }
  bool remove(const char* name) override { return SdMan.remove(path(name).c_str()); }
  int64_t fileSize(const char* name) override {
    FsFile f = SdMan.open(path(name).c_str(), O_RDONLY);
    return f ? static_cast<int64_t>(f.fileSize()) : -1;
  }
  int32_t readAt(const char* name, uint32_t offset, void* dst, uint32_t len) override {
    if (readName_ != name || !readFile_) {
      readFile_ = SdMan.open(path(name).c_str(), O_RDONLY);
      readName_ = name;
      if (!readFile_) return -1;
    }
    if (!readFile_.seekSet(offset)) return -1;
    return readFile_.read(static_cast<uint8_t*>(dst), len);
  }
  bool beginWrite(const char* name) override {
    readFile_.close();
    readName_.clear();
    writeFile_ = SdMan.open(path(name).c_str(), O_RDWR | O_CREAT | O_TRUNC);
    return static_cast<bool>(writeFile_);
  }
  bool write(const void* data, uint32_t len) override {
    return writeFile_.write(static_cast<const uint8_t*>(data), len) == len;
  }
  bool endWrite() override {
    const bool ok = writeFile_.sync();
    writeFile_.close();
    return ok;
  }
  int32_t readBackAt(uint32_t offset, void* dst, uint32_t len) override {
    if (!writeFile_) return -1;
    const uint64_t end = writeFile_.curPosition();
    if (!writeFile_.seekSet(offset)) return -1;
    const int32_t n = writeFile_.read(static_cast<uint8_t*>(dst), len);
    writeFile_.seekSet(end);
    return n;
  }

 private:
  std::string path(const char* name) const { return dir_ + "/" + name; }
  std::string dir_;
  std::string readName_;
  FsFile readFile_;
  FsFile writeFile_;
};

// --- state ------------------------------------------------------------------

SdBookSource bookSource;
SdCacheStorage cacheStorage;
xo::CpFamily fonts;
std::unique_ptr<xo::Reader> reader;
size_t chapter = 0;
uint32_t page = 0;
bool ready = false;
uint32_t pagesShown = 0;

void logFonts() {
  const auto& s = fonts.stats();
  Serial.printf("[FONT] memory %u B; glyph %u/%u, kern %u/%u, bitmap %u/%u hits/misses, %u reads\n",
                static_cast<unsigned>(fonts.memoryBytes()), s.glyphHits, s.glyphMisses, s.kernHits, s.kernMisses,
                s.bitmapHits, s.bitmapMisses, s.reads);
}

// Anti-aliasing (4 gray levels). Off: one black-and-white pass and one
// fast refresh per page (about 0.6 s). On: the B/W pass, two gray planes,
// a gray refresh and a restore pass (about 0.84 s). A firmware setting for
// now: change it and reflash.
constexpr bool kAntialias = false;
// The first (or only) pass of a page.
constexpr FrameFormat kFirstPass = kAntialias ? FrameFormat::X4Bw : FrameFormat::X4Sharp;

void message(const char* text) {
  Serial.printf("[MSG] %s\n", text);
}

// Lays out chapter `c` until it has at least `untilPages` pages (all of it
// by default), as CrossPoint does: a new chapter shows after its first
// pages, and the rest builds while the reader reads (continueBuild). Logs
// why and how long it took.
const xo::ChapterInfo& ensureLaidOut(size_t c, const char* why, uint32_t untilPages = UINT32_MAX) {
  const xo::ChapterInfo& now = reader->chapter(c);
  if (now.laidOut && (!now.partial || now.pages >= untilPages)) return now;
  const bool cached = reader->chapterReady(c);
  const uint32_t t0 = millis();
  const xo::ChapterInfo& info = reader->buildChapter(c, untilPages, [] { return true; });
  Serial.printf("[LAYOUT] ch %u %s (%s): %u pages%s, %u ms (unzip %u ms), %s, layout block peak %u B, min heap %u\n",
                static_cast<unsigned>(c), info.href, why, static_cast<unsigned>(info.pages),
                info.partial ? " so far" : "", static_cast<unsigned>(millis() - t0),
                static_cast<unsigned>(reader->layoutStats().extractMs), cached ? "from cache" : "laid out",
                static_cast<unsigned>(reader->layoutStats().layoutHighWater),
                static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  return info;
}

// Lays out the chapters that a step in `dir` from the current position
// enters (an empty chapter is skipped, as step() does).
void ensureStepLaidOut(int dir, size_t fromChapter, uint32_t fromPage, const char* why) {
  if (dir > 0) {
    if (fromPage + 1 < reader->chapter(fromChapter).pages) return;
    for (size_t c = fromChapter + 1; c < reader->chapterCount(); ++c) {
      // The whole chapter: the X4 has no memory to pause and continue a
      // build, so a stepwise build restarted at every press (a box every
      // 2 pages). See CLAUDE.md pitfall 19.
      if (ensureLaidOut(c, why).pages > 0) return;
    }
    return;
  }
  if (fromPage > 0) return;
  for (size_t c = fromChapter; c-- > 0;) {
    if (ensureLaidOut(c, why).pages > 0) return;  // all of it: the step goes to its last page
  }
}

// The chapter that a step in `dir` enters, or SIZE_MAX when it stays in
// the current chapter or the book ends.
size_t stepInto(int dir) {
  if (dir > 0) {
    if (page + 1 < reader->chapter(chapter).pages) return SIZE_MAX;
    if (reader->chapter(chapter).partial) return chapter;  // more pages to build in this chapter
    return chapter + 1 < reader->chapterCount() ? chapter + 1 : SIZE_MAX;
  }
  if (page > 0) return SIZE_MAX;
  return chapter > 0 ? chapter - 1 : SIZE_MAX;
}

// Draws `text` in black at (x, baseline) of the portrait page, in the
// regular face (no gray levels: the message shows in one refresh).
void drawTextBw(uint8_t* fb, const char* text, int32_t x, int32_t baseline, uint16_t sizePx) {
  freeink::font::RasterFont* face = fonts.face(0);
  if (face == nullptr) return;
  for (const char* s = text; *s != 0; ++s) {
    uint32_t cp = static_cast<uint8_t>(*s);
    if (cp == 0xE2 && static_cast<uint8_t>(s[1]) == 0x80 && static_cast<uint8_t>(s[2]) == 0xA6) {
      cp = 0x2026;  // the UTF-8 ellipsis
      s += 2;
    }
    const freeink::font::GlyphBitmap* g = face->rasterize(cp, sizePx);
    if (g == nullptr) continue;
    for (int32_t gy = 0; gy < g->height; ++gy) {
      for (int32_t gx = 0; gx < g->width; ++gx) {
        if (g->pixels[gy * g->width + gx] < 128) continue;
        const int32_t px = baseline + g->yoff + gy;    // portrait y -> panel column
        const int32_t py = 479 - (x + g->xoff + gx);  // portrait x -> panel row
        if (px < 0 || px >= 800 || py < 0 || py >= 480) continue;
        fb[py * 100 + (px >> 3)] &= static_cast<uint8_t>(~(0x80u >> (px & 7)));
      }
    }
    x += g->advance;
  }
}

// Shows `text` in a box over the current page, in one fast refresh.
// `fbHoldsPage`: the frame buffer still holds the shown page's B/W pass
// (from its restore pass), so the box is drawn straight over it, with no
// redraw (0.1-0.5 s less before the box shows).
void showWaitBox(const char* text, bool fbHoldsPage) {
  const uint32_t t0 = millis();
  uint8_t* fb = display.getFrameBuffer();
  if (!fbHoldsPage) {
    FrameTarget target{fb, 800, 480, 100, kFirstPass, FrameRotation::Portrait};
    memset(fb, 0xFF, 48000);
    if (reader->beginPage(chapter, page)) {
      reader->drawOpenPage(target);
      reader->endPage();
    }
  }
  // A white box with a black frame, 360 x 80, at the page centre.
  const int32_t bx = 60, by = 360, bw = 360, bh = 80;
  for (int32_t y = by; y < by + bh; ++y) {
    for (int32_t x = bx; x < bx + bw; ++x) {
      const bool edge = y < by + 3 || y >= by + bh - 3 || x < bx + 3 || x >= bx + bw - 3;
      const int32_t px = y, py = 479 - x;
      uint8_t& b = fb[py * 100 + (px >> 3)];
      const uint8_t bit = static_cast<uint8_t>(0x80u >> (px & 7));
      b = edge ? static_cast<uint8_t>(b & ~bit) : static_cast<uint8_t>(b | bit);
    }
  }
  drawTextBw(fb, text, bx + 28, by + 50, 24);
  display.displayBuffer(EInkDisplay::FAST_REFRESH);
  Serial.printf("[WAIT] box shown %u ms after the press handling started (%s)\n",
                static_cast<unsigned>(millis() - t0), fbHoldsPage ? "over the frame buffer" : "page redrawn");
}

// Draws one page in 4 gray levels, as CrossPoint draws a reader page: the
// black-and-white pass, then the LSB and MSB gray planes, then the B/W page
// again to restore the controller's baseline.
bool step(int dir);
void dropQueuedPresses(const char* why);

// The direction of the last turn: prepareNext() prepares the page in this
// direction, so a run of back turns is as fast as forward turns.
int prepDir = +1;

// The page opened ahead of time while the device waited (prepareNext()).
bool prepared = false;
size_t prepChapter = 0;
uint32_t prepPage = 0;
bool prepDrawn = false;
bool havePending = false;  // a press during the gray pass, for the next turn
uint8_t pendingButton = 0;  // the frame buffer already holds the prepared page's B/W pass
BookStatus prepStatus = BookStatus::Ok;

void showPage(uint32_t pressedAt = 0) {
  uint8_t* fb = display.getFrameBuffer();
  FrameTarget target{fb, 800, 480, 100, kFirstPass, FrameRotation::Portrait};
  const uint32_t t0 = millis();
  const bool wasPrepared = prepared && prepChapter == chapter && prepPage == page;
  BookStatus st = BookStatus::Ok;
  if (wasPrepared && prepDrawn) {
    st = prepStatus;  // the B/W pass is already in the frame buffer
  } else {
    if (!wasPrepared) {
      if (prepared) reader->endPage();
      if (!reader->beginPage(chapter, page)) {
        prepared = false;
        prepDrawn = false;
        message("cannot open the page");
        return;
      }
    }
    memset(fb, 0xFF, 48000);
    st = reader->drawOpenPage(target);
  }
  prepared = false;
  prepDrawn = false;
  const uint32_t t1 = millis();
  // AA off: images still get the gray refresh (text stays black and white),
  // because B/W images look poor. A page with no image: one pass, one refresh.
  const bool grayRefresh = kAntialias || reader->openPageHasImages();
  const xo::Reader::Parts grayParts = kAntialias ? xo::Reader::Parts::All : xo::Reader::Parts::ImagesOnly;
  if (!grayRefresh) {
    // One pass, one refresh: the frame buffer keeps the page (for the box).
    display.displayBuffer(pagesShown % 10 == 0 ? EInkDisplay::HALF_REFRESH : EInkDisplay::FAST_REFRESH);
    const uint32_t t2 = millis();
    dropQueuedPresses("before the new page was visible");
    const size_t storeUsed = reader->pageStoreUsed(), storeCap = reader->pageStoreCap();
    reader->endPage();
    ++pagesShown;
    Serial.printf("[PAGE] ch %u p %u/%u status %s: render bw %u ms, bw refresh %u ms, total %u ms (AA off); "
                  "glyph store %u/%u B\n",
                  static_cast<unsigned>(chapter), static_cast<unsigned>(page + 1),
                  static_cast<unsigned>(reader->chapter(chapter).pages), freeink::book::bookStatusName(st),
                  static_cast<unsigned>(t1 - t0), static_cast<unsigned>(t2 - t1), static_cast<unsigned>(t2 - t0),
                  static_cast<unsigned>(storeUsed), static_cast<unsigned>(storeCap));
    if (pressedAt != 0) {
      Serial.printf("[TURN] %s page: press to refresh start %u ms, press to page done %u ms (open+draw %u, "
                    "bw refresh %u)\n",
                    wasPrepared ? "prepared" : "cold", static_cast<unsigned>(t1 - pressedAt),
                    static_cast<unsigned>(t2 - pressedAt), static_cast<unsigned>(t1 - t0),
                    static_cast<unsigned>(t2 - t1));
    }
    logHeap("after page");
    return;
  }
  if (pagesShown % 10 == 0) {
    display.displayBuffer(EInkDisplay::HALF_REFRESH);
    display.preconditionGrayscale();
  } else {
    display.displayGrayscaleBase(EInkDisplay::FAST_REFRESH);
  }
  const uint32_t t2 = millis();
  // Presses until now came before the new page was visible: drop them (an
  // impatient second press). Presses from now on count (see loop()).
  dropQueuedPresses("before the new page was visible");
  memset(fb, 0x00, 48000);
  target.format = FrameFormat::X4GrayLsb;
  reader->drawOpenPage(target, grayParts);
  display.copyGrayscaleLsbBuffers(fb);
  memset(fb, 0x00, 48000);
  target.format = FrameFormat::X4GrayMsb;
  reader->drawOpenPage(target, grayParts);
  display.copyGrayscaleMsbBuffers(fb);
  const uint32_t t3 = millis();
  display.displayGrayBuffer();
  const uint32_t t4 = millis();
  memset(fb, 0xFF, 48000);
  target.format = kFirstPass;
  reader->drawOpenPage(target);
  const size_t storeUsed = reader->pageStoreUsed(), storeCap = reader->pageStoreCap();
  const bool listOk = reader->drawListComplete();
  reader->endPage();
  display.cleanupGrayscaleBuffers(fb);
  const uint32_t t5 = millis();
  ++pagesShown;
  Serial.printf("[PAGE] ch %u p %u/%u status %s: render bw %u ms, bw refresh %u ms, gray planes %u ms, "
                "gray refresh %u ms, restore %u ms, total %u ms; glyph store %u/%u B, draw list %s\n",
                static_cast<unsigned>(chapter), static_cast<unsigned>(page + 1),
                static_cast<unsigned>(reader->chapter(chapter).pages), freeink::book::bookStatusName(st),
                static_cast<unsigned>(t1 - t0), static_cast<unsigned>(t2 - t1), static_cast<unsigned>(t3 - t2),
                static_cast<unsigned>(t4 - t3), static_cast<unsigned>(t5 - t4), static_cast<unsigned>(t5 - t0),
                static_cast<unsigned>(storeUsed), static_cast<unsigned>(storeCap), listOk ? "used" : "NOT used");
  if (pressedAt != 0) {
    Serial.printf("[TURN] %s page: press to refresh start %u ms, press to page done %u ms "
                  "(open+draw %u, bw refresh %u, gray passes %u, gray refresh %u, restore %u)\n",
                  wasPrepared ? "prepared" : "cold", static_cast<unsigned>(t1 - pressedAt),
                  static_cast<unsigned>(t5 - pressedAt), static_cast<unsigned>(t1 - t0),
                  static_cast<unsigned>(t2 - t1), static_cast<unsigned>(t3 - t2), static_cast<unsigned>(t4 - t3),
                  static_cast<unsigned>(t5 - t4));
  }
  logHeap("after page");
}

// Position after one step, without moving there.
bool peek(int dir, size_t* c, uint32_t* p) {
  const size_t saveC = chapter;
  const uint32_t saveP = page;
  const bool ok = step(dir);
  *c = chapter;
  *p = page;
  chapter = saveC;
  page = saveP;
  return ok;
}

// While the device waits: open the next page, read its glyphs and image
// levels, so a press can start the refresh at once.
// The stepwise build of the current chapter (as CrossPoint's background
// build): after a page shows, lay out the rest of a partial chapter one page
// at a time, and stop at any press (the press is kept and handled next).
// Returns false when a press stopped it. No page may be open meanwhile: the
// build uses the work block.
bool continueBuild() {
  if (!reader->chapter(chapter).partial) return true;
  if (prepared) {
    reader->endPage();
    prepared = false;
    prepDrawn = false;
  }
  const uint32_t before = reader->chapter(chapter).pages;
  const uint32_t t0 = millis();
  bool pressed = false;
  const xo::ChapterInfo& info = reader->buildChapter(chapter, 0, [&pressed] {
    uint8_t b = 0;
    if (!input.popPress(b)) return false;
    pendingButton = b;
    havePending = true;
    pressed = true;
    return true;
  });
  Serial.printf("[BUILD] ch %u: %u -> %u pages%s in %u ms%s\n", static_cast<unsigned>(chapter),
                static_cast<unsigned>(before), static_cast<unsigned>(info.pages), info.partial ? " (partial)" : " (complete)",
                static_cast<unsigned>(millis() - t0), pressed ? ", stopped by a press" : "");
  return !pressed;
}

void prepareNext() {
  // Layout and page drawing share one work block: no page may be open
  // while a chapter is laid out.
  if (prepared) {
    reader->endPage();
    prepared = false;
    prepDrawn = false;
  }
  // As CrossPoint: no layout in advance. On a chapter's last page, prepare
  // the next chapter's first page only if that chapter is laid out or in
  // the cache (reading its index takes about 50 ms). Otherwise a press lays
  // it out behind the "Preparing chapter" box, so a press never waits on a
  // silent layout.
  const size_t into = stepInto(prepDir);
  if (into != SIZE_MAX && !reader->chapter(into).laidOut) {
    if (!reader->chapterReady(into)) {
      Serial.printf("[PREP] ch %u not laid out: it is laid out on the press\n", static_cast<unsigned>(into));
      return;
    }
    ensureStepLaidOut(prepDir, chapter, page, prepDir > 0 ? "next chapter, cached" : "previous chapter, cached");
  }
  size_t c = 0;
  uint32_t p = 0;
  if (!peek(prepDir, &c, &p)) return;
  const uint32_t t0 = millis();
  Serial.printf("[PREP] start ch %u p %u\n", static_cast<unsigned>(c), static_cast<unsigned>(p + 1));
  if (reader->beginPage(c, p)) {
    prepared = true;
    prepChapter = c;
    prepPage = p;
    // Draw its B/W pass now: the frame buffer is free while the device waits
    // (the panel keeps the shown page in its own RAM).
    uint8_t* fb = display.getFrameBuffer();
    FrameTarget target{fb, 800, 480, 100, kFirstPass, FrameRotation::Portrait};
    memset(fb, 0xFF, 48000);
    prepStatus = reader->drawOpenPage(target);
    prepDrawn = true;
    Serial.printf("[PREP] ch %u p %u ready in %u ms\n", static_cast<unsigned>(c), static_cast<unsigned>(p + 1),
                  static_cast<unsigned>(millis() - t0));
  }
}

// Drops queued presses and logs how many (`why` says when).
void dropQueuedPresses(const char* why) {
  uint8_t ignored = 0;
  int n = 0;
  while (input.popPress(ignored)) ++n;
  if (n > 0) Serial.printf("[INPUT] dropped %d press(es): %s\n", n, why);
}

bool step(int dir) {
  if (dir > 0) {
    if (page + 1 < reader->chapter(chapter).pages) {
      ++page;
      return true;
    }
    if (reader->chapter(chapter).partial) return false;  // its next page is not built
    for (size_t c = chapter + 1; c < reader->chapterCount(); ++c) {
      if (reader->layoutChapter(c).pages > 0) {
        chapter = c;
        page = 0;
        return true;
      }
    }
    return false;
  }
  if (page > 0) {
    --page;
    return true;
  }
  for (size_t c = chapter; c-- > 0;) {
    const uint32_t n = reader->layoutChapter(c).pages;
    if (n > 0) {
      chapter = c;
      page = n - 1;
      return true;
    }
  }
  return false;
}

std::string findBook() {
  if (SdMan.exists("/xo/book.epub")) return "/xo/book.epub";
  for (const String& name : SdMan.listFiles("/xo", 100)) {
    if (name.endsWith(".epub")) return std::string("/xo/") + name.c_str();
  }
  return std::string();
}

// Rewrites `path` into one contiguous piece (SdFat preAllocate), so seeks
// are one calculation, not a walk along the cluster chain. Font files copied
// into the gaps of deleted files end up fragmented (the 34 MB CJK body
// sizes were). Runs once per file. Returns true when the file is now whole.
bool makeContiguous(const std::string& path) {
  FsFile in = SdMan.open(path.c_str(), O_RDONLY);
  if (!in) return false;
  if (in.contiguousRange(nullptr, nullptr)) return true;
  const uint64_t size = in.fileSize();
  const std::string tmp = path + ".tmp";
  SdMan.remove(tmp.c_str());
  FsFile out = SdMan.open(tmp.c_str(), O_RDWR | O_CREAT | O_TRUNC);
  if (!out || !out.preAllocate(size)) {
    Serial.printf("[FONT] %s: no contiguous space of %u bytes\n", path.c_str(), static_cast<unsigned>(size));
    out.close();
    SdMan.remove(tmp.c_str());
    return false;
  }
  const uint32_t t0 = millis();
  constexpr size_t kChunk = 16 * 1024;
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[kChunk]);
  bool ok = buf != nullptr;
  uint64_t done = 0;
  while (ok && done < size) {
    const int n = in.read(buf.get(), kChunk);
    ok = n > 0 && out.write(buf.get(), static_cast<size_t>(n)) == static_cast<size_t>(n);
    done += n > 0 ? static_cast<uint64_t>(n) : 0;
  }
  ok = ok && done == size && out.sync();
  in.close();
  out.close();
  if (ok) ok = SdMan.remove(path.c_str()) && SdMan.rename(tmp.c_str(), path.c_str());
  if (!ok) SdMan.remove(tmp.c_str());
  Serial.printf("[FONT] %s rewritten in one piece: %s, %u KB in %u ms\n", path.c_str(), ok ? "ok" : "FAILED",
                static_cast<unsigned>(size / 1024), static_cast<unsigned>(millis() - t0));
  return ok;
}

bool loadFonts() {
  int count = 0;
  int contiguousCount = 0;
  for (const String& name : SdMan.listFiles("/xo/fonts", 64)) {
    if (!name.endsWith(".cpfont")) continue;
    makeContiguous(std::string("/xo/fonts/") + name.c_str());
    FsFile f = SdMan.open((std::string("/xo/fonts/") + name.c_str()).c_str(), O_RDONLY);
    if (f) {
      auto file = std::make_unique<SdFontFile>(std::move(f));
      const bool contiguous = file->contiguous();
      if (fonts.addFile(name.c_str(), std::move(file))) {
        ++count;
        if (contiguous) ++contiguousCount;
        else Serial.printf("[FONT] %s is fragmented on the card: slow seeks\n", name.c_str());
      }
    }
  }
  std::string error;
  if (!fonts.finish(&error)) {
    Serial.printf("[ERR] fonts: %s\n", error.c_str());
    return false;
  }
  Serial.printf("[FONT] %d files (%d stored in one piece: fast seeks): %s\n", count, contiguousCount,
                fonts.describe().c_str());
  return true;
}

}  // namespace

void setup() {
  BoardConfig::holdPowerRails();
  Serial.begin(115200);
  const uint32_t waitUntil = millis() + 3000;  // give the USB serial monitor time to attach
  while (!Serial && millis() < waitUntil) delay(10);
  Serial.println("\n[XO] XOReader X4 spike");
  logHeap("boot");

  BoardConfig::selectDevice(BoardConfig::Board::XteinkX4);
  freeink::applyXteinkDisplayController();
  SPI.begin(8, 7, 10, 21);
  input.begin();
  // A background task reads the buttons and queues each press, so a press
  // during a page refresh (1-2 s) is not lost. loop() drains the queue.
  input.beginAsync();
  if (!SdMan.begin()) {
    message("SD card did not start");
    return;
  }
  display.begin();
  // Reader mode, as CrossPoint sets it while a book is open: the driver uses
  // its page-turn waveform for book pages.
  display.setReaderRefresh(true);
  logHeap("hardware ready");

  if (!loadFonts()) return;
  logHeap("fonts");
  const std::string bookPath = findBook();
  if (bookPath.empty() || !bookSource.open(bookPath.c_str())) {
    message("no book: copy an EPUB to /xo/book.epub");
    return;
  }
  if (!cacheStorage.init("/xo/cache")) {
    message("cannot create /xo/cache");
    return;
  }
#ifdef XO_CLEAR_CACHE
  // Test build (env x4-cold): start with an empty cache on every boot.
  {
    int removed = 0;
    for (int round = 0; round < 50; ++round) {
      const std::vector<String> names = SdMan.listFiles("/xo/cache", 200);
      if (names.empty()) break;
      for (const String& n : names) removed += SdMan.remove((String("/xo/cache/") + n).c_str()) ? 1 : 0;
    }
    Serial.printf("[CACHE] cleared: %d files removed\n", removed);
  }
#endif

  // Memory blocks for the X4. The host uses 256/192/128/128/64 KB; these
  // are the first guess, and the log shows each block's peak.
  xo::ArenaBudget budget;
  // Host estimates (xo-render --x4-limit, --work): layout and render share
  // one block. Chapters and images are extracted to the cache first (no
  // inflate state while a chapter is laid out or an image decoded), so 64 KB
  // gives the same pages as 100 KB on the corpus. The book stylesheet is
  // sized to the book (16-28 KB, capped here); expat takes 10-14 KB of heap.
  budget.book = 32 * 1024;
  budget.layout = 64 * 1024;  // layout peak 40-60 KB; PNG decode about 55 KB
  budget.render = 0;
  budget.sheet = 32 * 1024;
  budget.index = 8 * 1024;
  budget.glyph = 0;
  Serial.printf("[MEM] budget: book %u, layout %u, render %u, sheet %u, index %u\n",
                static_cast<unsigned>(budget.book), static_cast<unsigned>(budget.layout),
                static_cast<unsigned>(budget.render), static_cast<unsigned>(budget.sheet),
                static_cast<unsigned>(budget.index));

  // Check that the blocks fit before they are allocated (an allocation
  // failure would stop the firmware).
  // The book stylesheet goes into the free part of the book block, so
  // budget.sheet is only a cap, not a separate block.
  const size_t need = budget.book + budget.layout + budget.index + 18 * 1024;  // + expat
  const size_t freeNow = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  Serial.printf("[MEM] blocks need %u B (largest %u B); free %u B, largest free block %u B; %d B left after\n",
                static_cast<unsigned>(need), static_cast<unsigned>(budget.layout), static_cast<unsigned>(freeNow),
                static_cast<unsigned>(largest), static_cast<int>(freeNow) - static_cast<int>(need));
  if (freeNow < need + 8 * 1024 || largest < budget.layout) {
    message("the memory blocks do not fit on this device; stopped before allocating (see [MEM])");
    return;
  }
  reader = std::make_unique<xo::Reader>();
  reader->setBudget(budget);
  reader->useFonts(&fonts);
  xo::Options options;
  options.sizePt = 14;
  options.antialias = kAntialias;
  std::string error;
  const uint32_t t0 = millis();
  bool opened = false;
  try {
    opened = reader->openWith(bookSource, cacheStorage, options, &error);
  } catch (const std::bad_alloc&) {
    error = "memory allocation failed (std::bad_alloc)";
  }
  if (!opened) {
    Serial.printf("[ERR] open %s: %s\n", bookPath.c_str(), error.c_str());
    logHeap("open failed");
    return;
  }
  Serial.printf("[BOOK] %s: %u chapters, %u CSS rules, open %u ms, book block peak %u B, sheet block peak %u B\n",
                bookPath.c_str(), static_cast<unsigned>(reader->chapterCount()), reader->cssRules(),
                static_cast<unsigned>(millis() - t0), static_cast<unsigned>(reader->bookArenaHighWater()),
                static_cast<unsigned>(reader->sheetArenaHighWater()));
  logHeap("book open");

  // Chapters are laid out when needed (ensureLaidOut), not all at boot.
  const uint32_t tl = millis();
  try {
    ensureLaidOut(0, "boot");
  } catch (const std::bad_alloc&) {
    Serial.println("[ERR] chapter 0: memory allocation failed");
    logHeap("bad_alloc");
    return;
  }
  Serial.printf("[BOOT] first chapter ready %u ms after the book opened\n", static_cast<unsigned>(millis() - tl));
  logFonts();
  logHeap("first chapter");

  // Automatic page-turn benchmark: 8 text pages from the first chapter with
  // body text, the image pages (PNG and JPEG) of chapter VIII, then the title
  // page. The last one stays on screen.
  ready = true;
#ifdef XO_NO_BENCH
  // Test build (env x4-cold): no benchmark, so no chapter is laid out in
  // advance. Start at the title page.
  chapter = 0;
  page = 0;
  showPage();
#else
  struct Stop {
    size_t chapter;
    uint32_t page;
  };
  std::vector<Stop> stops;
  for (size_t c = 0; c < reader->chapterCount() && stops.size() < 8; ++c) {
    if (strstr(reader->chapter(c).href, "chapter-1.") == nullptr && stops.empty()) continue;
    ensureLaidOut(c, "benchmark");
    for (uint32_t p = 0; p < reader->chapter(c).pages && stops.size() < 8; ++p) stops.push_back({c, p});
  }
  // Chapters 5-7 (lists, tables, small caps) and IX-X (Vietnamese, other
  // scripts): the largest glyph sets.
  for (size_t c = 0; c < reader->chapterCount(); ++c) {
    const std::string h = reader->chapter(c).href;
    if (h.find("chapter-5.") != std::string::npos || h.find("chapter-6.") != std::string::npos ||
        h.find("chapter-7.") != std::string::npos || h.find("chapter-9.") != std::string::npos ||
        h.find("chapter-10.") != std::string::npos) {
      ensureLaidOut(c, "benchmark");
      for (uint32_t p = 0; p < reader->chapter(c).pages; ++p) stops.push_back({c, p});
    }
  }
  for (size_t c = 0; c < reader->chapterCount(); ++c) {
    if (strstr(reader->chapter(c).href, "chapter-8.") != nullptr) {
      ensureLaidOut(c, "benchmark");
      for (uint32_t p = 0; p < reader->chapter(c).pages; ++p) stops.push_back({c, p});
    }
  }
  stops.push_back({0, 0});
  Serial.printf("[BENCH] %u pages\n", static_cast<unsigned>(stops.size()));
  for (const Stop& s : stops) {
    chapter = s.chapter;
    page = s.page;
    showPage();
    delay(300);
  }
  // Prepared turns: 5 simulated presses from chapter-1, each after the
  // next page was prepared, as when a reader waits on a page.
  for (size_t c = 0; c < reader->chapterCount(); ++c) {
    if (strstr(reader->chapter(c).href, "chapter-1.") != nullptr) {
      chapter = c;
      page = 0;
    }
  }
  showPage();
  for (int i = 0; i < 5; ++i) {
    prepareNext();
    delay(500);
    const uint32_t pressedAt = millis();
    if (!step(+1)) break;
    showPage(pressedAt);
  }
  Serial.println("[BENCH] done");
#endif
  dropQueuedPresses("during the benchmark");
  prepareNext();
}

void loop() {
  if (!ready) {
    delay(50);
    return;
  }
  // One press, one turn. Presses before a new page is visible are dropped
  // (showPage); one press after it, during the gray pass, turns the next
  // page right after the gray pass.
  uint8_t button = 0;
  if (havePending) {
    button = pendingButton;
    havePending = false;
  } else if (!input.popPress(button)) {
    delay(10);
    return;
  }
  dropQueuedPresses("same burst as the press being handled");  // at most one turn per burst
  const uint32_t pressedAt = millis();
  Serial.printf("[INPUT] press %u at %u ms\n", button, static_cast<unsigned>(pressedAt));
  int dir = 0;
  if (button == InputManager::BTN_DOWN || button == InputManager::BTN_RIGHT) dir = +1;
  if (button == InputManager::BTN_UP || button == InputManager::BTN_LEFT) dir = -1;
  if (button == InputManager::BTN_CONFIRM) {
    logHeap("on request");
    logFonts();
  }
  if (dir == 0 && button != InputManager::BTN_CONFIRM) {
    Serial.printf("[INPUT] button %u: no action\n", button);
  }
  // A step into a chapter with no layout in memory: close any prepared page
  // first (the layout reuses the work block). With no cache file either,
  // show a message, because the layout can take some seconds.
  const size_t into = dir == 0 ? SIZE_MAX : stepInto(dir);
  // More pages of the current chapter than built so far (stepwise build).
  const bool needMore = dir > 0 && into == chapter && reader->chapter(chapter).partial;
  // Going back into a chapter whose last pages are not built yet.
  const bool needAll = dir < 0 && into != SIZE_MAX && reader->chapter(into).partial;
  if (needMore || needAll) {
    const bool fbHoldsPage = !prepDrawn;
    if (prepared) {
      reader->endPage();
      prepared = false;
      prepDrawn = false;
    }
    showWaitBox("Preparing chapter\u2026", fbHoldsPage);
    if (needMore) ensureLaidOut(chapter, "more pages on press", page + 2);
    else ensureLaidOut(into, "on press, back");
  }
  const size_t intoNow = dir == 0 ? SIZE_MAX : stepInto(dir);
  if (intoNow != SIZE_MAX && !reader->chapter(intoNow).laidOut) {
    // The frame buffer holds the shown page unless a prepared page was
    // drawn into it while waiting.
    const bool fbHoldsPage = !prepDrawn;
    if (prepared) {
      reader->endPage();
      prepared = false;
      prepDrawn = false;
    }
    const bool cached = reader->chapterReady(intoNow);
    if (!cached) showWaitBox("Preparing chapter\u2026", fbHoldsPage);
    ensureStepLaidOut(dir, chapter, page, cached ? "on press, cached" : "on press");
  }
  const bool moved_ok = dir != 0 && step(dir);
  if (dir != 0 && !moved_ok) Serial.println("[INPUT] no page in that direction");
  if (moved_ok) {
    Serial.printf("[INPUT] turn to ch %u p %u\n", static_cast<unsigned>(chapter), static_cast<unsigned>(page + 1));
    prepDir = dir;
    showPage(pressedAt);
    uint8_t queued = 0;
    if (input.popPress(queued)) {
      // A press during the gray pass: keep it for the next loop() round,
      // before any preparation (a prepared page would not match it anyway).
      pendingButton = queued;
      havePending = true;
      Serial.println("[INPUT] press during the gray pass: kept for the next turn");
      dropQueuedPresses("after the kept press");
      return;
    }
    if (!continueBuild()) return;  // a press stopped the build: handle it first
    prepareNext();
  }
}
