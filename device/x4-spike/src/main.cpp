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
  explicit SdFontFile(FsFile file) : file_(std::move(file)) {}
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    if (!file_.seekSet(offset)) return -1;
    return file_.read(static_cast<uint8_t*>(dst), len);
  }
  uint32_t size() const override { return static_cast<uint32_t>(const_cast<FsFile&>(file_).fileSize()); }

 private:
  FsFile file_;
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

void message(const char* text) {
  Serial.printf("[MSG] %s\n", text);
}

// Draws one page in 4 gray levels, as CrossPoint draws a reader page: the
// black-and-white pass, then the LSB and MSB gray planes, then the B/W page
// again to restore the controller's baseline.
bool step(int dir);
void dropQueuedPresses(const char* why);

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
  FrameTarget target{fb, 800, 480, 100, FrameFormat::X4Bw, FrameRotation::Portrait};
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
  reader->drawOpenPage(target);
  display.copyGrayscaleLsbBuffers(fb);
  memset(fb, 0x00, 48000);
  target.format = FrameFormat::X4GrayMsb;
  reader->drawOpenPage(target);
  display.copyGrayscaleMsbBuffers(fb);
  const uint32_t t3 = millis();
  display.displayGrayBuffer();
  const uint32_t t4 = millis();
  memset(fb, 0xFF, 48000);
  target.format = FrameFormat::X4Bw;
  reader->drawOpenPage(target);
  reader->endPage();
  display.cleanupGrayscaleBuffers(fb);
  const uint32_t t5 = millis();
  ++pagesShown;
  Serial.printf("[PAGE] ch %u p %u/%u status %s: render bw %u ms, bw refresh %u ms, gray planes %u ms, "
                "gray refresh %u ms, restore %u ms, total %u ms\n",
                static_cast<unsigned>(chapter), static_cast<unsigned>(page + 1),
                static_cast<unsigned>(reader->chapter(chapter).pages), freeink::book::bookStatusName(st),
                static_cast<unsigned>(t1 - t0), static_cast<unsigned>(t2 - t1), static_cast<unsigned>(t3 - t2),
                static_cast<unsigned>(t4 - t3), static_cast<unsigned>(t5 - t4), static_cast<unsigned>(t5 - t0));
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
void prepareNext() {
  size_t c = 0;
  uint32_t p = 0;
  if (!peek(+1, &c, &p)) return;
  const uint32_t t0 = millis();
  Serial.printf("[PREP] start ch %u p %u\n", static_cast<unsigned>(c), static_cast<unsigned>(p + 1));
  if (reader->beginPage(c, p)) {
    prepared = true;
    prepChapter = c;
    prepPage = p;
    // Draw its B/W pass now: the frame buffer is free while the device waits
    // (the panel keeps the shown page in its own RAM).
    uint8_t* fb = display.getFrameBuffer();
    FrameTarget target{fb, 800, 480, 100, FrameFormat::X4Bw, FrameRotation::Portrait};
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

bool loadFonts() {
  int count = 0;
  for (const String& name : SdMan.listFiles("/xo/fonts", 64)) {
    if (!name.endsWith(".cpfont")) continue;
    FsFile f = SdMan.open((std::string("/xo/fonts/") + name.c_str()).c_str(), O_RDONLY);
    if (f && fonts.addFile(name.c_str(), std::make_unique<SdFontFile>(std::move(f)))) ++count;
  }
  std::string error;
  if (!fonts.finish(&error)) {
    Serial.printf("[ERR] fonts: %s\n", error.c_str());
    return false;
  }
  Serial.printf("[FONT] %d files: %s\n", count, fonts.describe().c_str());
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

  // Memory blocks for the X4. The host uses 256/192/128/128/64 KB; these
  // are the first guess, and the log shows each block's peak.
  xo::ArenaBudget budget;
  // Host estimates (xo-render --x4-limit): layout and render share one
  // block (87-89 KB peak); the book stylesheet is sized to the book (16-28 KB,
  // capped here); expat takes 15-17 KB of heap outside the blocks.
  budget.book = 32 * 1024;
  budget.layout = 100 * 1024;  // a PNG page needs about 98 KB (two inflaters)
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

  // Lay out every chapter (cached files from an earlier boot are reused).
  uint32_t pages = 0;
  double totalMs = 0;
  size_t layoutPeak = 0;
  for (size_t c = 0; c < reader->chapterCount(); ++c) {
    const xo::ChapterInfo* infoPtr = nullptr;
    try {
      infoPtr = &reader->layoutChapter(c);
    } catch (const std::bad_alloc&) {
      Serial.printf("[ERR] chapter %u: memory allocation failed\n", static_cast<unsigned>(c));
      logHeap("bad_alloc");
      return;
    }
    const xo::ChapterInfo& info = *infoPtr;
    pages += info.pages;
    totalMs += info.layoutMs;
    if (info.layoutHighWater > layoutPeak) layoutPeak = info.layoutHighWater;
    Serial.printf("[LAYOUT] ch %3u %-40s %s %4u pages %8.0f ms, layout block peak %u B, min heap %u\n",
                  static_cast<unsigned>(c), info.href.c_str(), freeink::book::bookStatusName(info.status),
                  static_cast<unsigned>(info.pages), info.layoutMs, static_cast<unsigned>(info.layoutHighWater),
                  static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  }
  Serial.printf("[LAYOUT] total: %u pages, %.0f ms, layout block peak %u B\n", static_cast<unsigned>(pages),
                totalMs, static_cast<unsigned>(layoutPeak));
  logFonts();
  logHeap("all chapters");

  // Automatic page-turn benchmark: 8 text pages from the first chapter with
  // body text, the image pages (PNG and JPEG) of chapter VIII, then the title
  // page. The last one stays on screen.
  ready = true;
  struct Stop {
    size_t chapter;
    uint32_t page;
  };
  std::vector<Stop> stops;
  for (size_t c = 0; c < reader->chapterCount() && stops.size() < 8; ++c) {
    if (reader->chapter(c).href.find("chapter-1.") == std::string::npos && stops.empty()) continue;
    for (uint32_t p = 0; p < reader->chapter(c).pages && stops.size() < 8; ++p) stops.push_back({c, p});
  }
  for (size_t c = 0; c < reader->chapterCount(); ++c) {
    if (reader->chapter(c).href.find("chapter-8.") != std::string::npos) {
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
    if (reader->chapter(c).href.find("chapter-1.") != std::string::npos) {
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
  const bool moved_ok = dir != 0 && step(dir);
  if (dir != 0 && !moved_ok) Serial.println("[INPUT] no page in that direction");
  if (moved_ok) {
    Serial.printf("[INPUT] turn to ch %u p %u\n", static_cast<unsigned>(chapter), static_cast<unsigned>(page + 1));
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
    prepareNext();
  }
}
