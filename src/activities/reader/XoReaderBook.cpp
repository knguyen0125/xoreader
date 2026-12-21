#include "XoReaderBook.h"

#if XO_ENGINE

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <BuildScratch.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <render/PageRenderer.h>

#include <cstring>
#include <new>
#include <utility>

namespace {

using freeink::book::BookSource;
using freeink::book::CacheStorage;
using freeink::book::FrameFormat;
using freeink::book::FrameRotation;
using freeink::book::FrameTarget;

// The engine's fonts: the .cpfont family copied to the SD card by
// scripts/stage-x4-sd.sh in the XOReader repo.
constexpr const char* kFontDir = "/xo/fonts";
constexpr const char* kCacheRoot = "/.crosspoint/xo";

// Time and count of SD access by kind, for the [LAYOUT] and [PAGE] logs.
struct IoStat {
  uint32_t count = 0;
  uint32_t us = 0;
};
struct IoStats {
  IoStat font, book, cacheRead, cacheWrite;
};
IoStats gIo;

class IoTimer {
 public:
  explicit IoTimer(IoStat& s) : s_(s), t0_(micros()) {}
  ~IoTimer() {
    ++s_.count;
    s_.us += micros() - t0_;
  }

 private:
  IoStat& s_;
  uint32_t t0_;
};

uint32_t fnv1a(const std::string& s) {
  uint32_t h = 2166136261u;
  for (const char c : s) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
  return h;
}

class SdBookSource : public BookSource {
 public:
  bool open(const std::string& path) {
    if (!Storage.openFileForRead("XO", path, file_)) return false;
    file_.markContiguous();  // fast seeks when stored in one piece
    return true;
  }
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
    IoTimer t(gIo.book);
    if (!file_.seekSet(static_cast<size_t>(offset))) return -1;
    return file_.read(dst, len);
  }
  uint64_t size() const override { return const_cast<HalFile&>(file_).fileSize(); }

 private:
  HalFile file_;
};

// A font file opened on demand: the family keeps only the files it reads
// open (release() frees the handle, about 0.6 KB).
class SdFontFile : public xo::FontFileSource {
 public:
  SdFontFile(HalFile file, std::string path) : file_(std::move(file)), path_(std::move(path)) {
    size_ = static_cast<uint32_t>(file_.fileSize());
    // Fast seeks when stored in one piece (XOReader pitfall 20: the 34 MB
    // CJK font files make every read walk the cluster chain otherwise).
    contiguous_ = file_.markContiguous();
  }
  bool contiguous() const { return contiguous_; }
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    IoTimer t(gIo.font);
    if (!file_) {
      file_ = Storage.open(path_.c_str(), O_RDONLY);
      if (!file_) return -1;
      file_.markContiguous();
    }
    if (!file_.seekSet(offset)) return -1;
    return file_.read(dst, len);
  }
  uint32_t size() const override { return size_; }
  void release() override {
    if (file_) file_.close();
    file_ = HalFile();  // frees the handle's memory too
  }

 private:
  HalFile file_;
  std::string path_;
  uint32_t size_ = 0;
  bool contiguous_ = false;
};

// Page cache files of one book in one folder; one file is written at a time.
// A file is written under a temporary name and renamed when it is complete
// (as ProgressFile.h): a power loss or a crash during a write never leaves a
// broken file under its real name, and never damages an older one (on FAT, a
// file cut off while it is rewritten in place can stay broken for good).
class SdCacheStorage : public CacheStorage {
 public:
  bool init(const std::string& dir) {
    dir_ = dir;
    return Storage.ensureDirectoryExists(dir.c_str());
  }
  bool exists(const char* name) override { return Storage.exists(path(name).c_str()); }
  bool remove(const char* name) override {
    closeRead();
    return Storage.remove(path(name).c_str());
  }
  int64_t fileSize(const char* name) override {
    HalFile f = Storage.open(path(name).c_str(), O_RDONLY);
    return f ? static_cast<int64_t>(f.fileSize()) : -1;
  }
  int32_t readAt(const char* name, uint32_t offset, void* dst, uint32_t len) override {
    IoTimer t(gIo.cacheRead);
    if (readName_ != name || !readFile_) {
      readFile_ = Storage.open(path(name).c_str(), O_RDONLY);
      readName_ = name;
      if (!readFile_) return -1;
    }
    if (!readFile_.seekSet(offset)) return -1;
    return readFile_.read(dst, len);
  }
  bool beginWrite(const char* name) override {
    closeRead();
    writeName_ = name;
    for (const char* tmp : {"write.tmp", "write2.tmp"}) {  // the second one if the first cannot be written
      tmpName_ = tmp;
      Storage.remove(path(tmp).c_str());
      writeFile_ = Storage.open(path(tmp).c_str(), O_RDWR | O_CREAT | O_TRUNC);
      if (writeFile_) return true;
    }
    return false;
  }
  bool write(const void* data, uint32_t len) override {
    IoTimer t(gIo.cacheWrite);
    return writeFile_ && writeFile_.write(data, len) == len;
  }
  bool endWrite() override {
    if (!writeFile_) return false;
    // Before the layout frees its memory: what a chapter needs.
    LOG_INF("XO", "[MEM] end of writing %s: free %u, largest %u", writeName_.c_str(),
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    writeFile_.flush();
    if (!writeFile_.close()) return false;
    const std::string to = path(writeName_.c_str()), from = path(tmpName_);
    Storage.remove(to.c_str());
    if (Storage.rename(from.c_str(), to.c_str())) return true;
    LOG_ERR("XO", "cannot rename %s to %s", from.c_str(), to.c_str());
    return false;
  }
  int32_t readBackAt(uint32_t offset, void* dst, uint32_t len) override {
    if (!writeFile_) return -1;
    const size_t end = writeFile_.position();
    if (!writeFile_.seekSet(offset)) return -1;
    const int32_t n = writeFile_.read(dst, len);
    writeFile_.seekSet(end);
    return n;
  }

 private:
  std::string path(const char* name) const { return dir_ + "/" + name; }
  // HalFile asserts on close() when it was never opened.
  void closeRead() {
    if (readFile_) readFile_.close();
    readName_.clear();
  }
  std::string dir_;
  std::string readName_;
  std::string writeName_;
  const char* tmpName_ = "";
  HalFile readFile_;
  HalFile writeFile_;
};

std::unique_ptr<XoReaderBook> gBook;

// One log line: SD access since `before`, and font cache misses since `fb`.
void logIo(const char* what, const IoStats& before, const xo::CpFamily::Stats& fb, const xo::CpFamily::Stats& fa) {
  const auto d = [](const IoStat& a, const IoStat& b) { return std::make_pair(a.count - b.count, (a.us - b.us) / 1000); };
  const auto f = d(gIo.font, before.font), b = d(gIo.book, before.book), r = d(gIo.cacheRead, before.cacheRead),
             w = d(gIo.cacheWrite, before.cacheWrite);
  LOG_INF("XO", "[IO] %s: font %u reads %u ms, book %u reads %u ms, cache read %u/%u ms, write %u/%u ms; "
          "glyph miss %u, kern miss %u, bitmap miss %u, style loads %u",
          what, f.first, f.second, b.first, b.second, r.first, r.second, w.first, w.second,
          fa.glyphMisses - fb.glyphMisses, fa.kernMisses - fb.kernMisses, fa.bitmapMisses - fb.bitmapMisses,
          fa.styleLoads - fb.styleLoads + fa.layoutLoads - fb.layoutLoads);
}

void logHeap(const char* what) {
  TaskHandle_t loop = xTaskGetHandle("loopTask");
  LOG_INF("XO", "[MEM] %s: free %u, min %u, largest %u, stack left %u, loop stack left %u", what,
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
          static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
          static_cast<unsigned>(loop != nullptr ? uxTaskGetStackHighWaterMark(loop) : 0));
}

}  // namespace

struct XoReaderBook::Files {
  SdBookSource book;
  SdCacheStorage cache;
};

// Runs `fn` with CrossPoint's frame buffer (48 KB) lent to the engine as
// its layout memory. Without it, the engine uses its work block.
template <typename Fn>
void withFrameBufferScratch(GfxRenderer& renderer, xo::Reader& reader, Fn fn) {
  GfxRenderer::FrameBufferLoan loan(renderer);
  size_t size = 0;
  uint8_t* scratch = buildscratch::claim(32 * 1024, &size);
  if (scratch == nullptr) LOG_ERR("XO", "frame buffer not lent: layout uses the work block");
  reader.setLayoutScratch(scratch, size);
  fn();
  reader.setLayoutScratch(nullptr, 0);
  if (scratch != nullptr) buildscratch::release(scratch);
  loan.end();
}

XoReaderBook* XoReaderBook::get(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer) {
  if (gBook && gBook->path_ == epubPath && gBook->layout_ == layout) return gBook.get();
  gBook.reset();  // free the old book first: its blocks are large
  std::unique_ptr<XoReaderBook> book(new (std::nothrow) XoReaderBook());
  if (!book || !book->open(epubPath, layout, renderer)) return nullptr;
  gBook = std::move(book);
  return gBook.get();
}

void XoReaderBook::close() { gBook.reset(); }

void XoReaderBook::deleteCache(const std::string& epubPath) {
  gBook.reset();  // its files are open
  char dirName[64];
  snprintf(dirName, sizeof(dirName), "%s/%08x", kCacheRoot, static_cast<unsigned>(fnv1a(epubPath)));
  const bool ok = Storage.removeDir(dirName);
  LOG_INF("XO", "[CACHE] deleted %s: %s", dirName, ok ? "ok" : "failed");
}

XoReaderBook::~XoReaderBook() = default;

bool XoReaderBook::open(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer) {
  path_ = epubPath;
  layout_ = layout;
  logHeap("before open");
  files_.reset(new (std::nothrow) Files());
  fonts_.reset(new (std::nothrow) xo::CpFamily());
  reader_.reset(new (std::nothrow) xo::Reader());
  if (!files_ || !fonts_ || !reader_) return false;

  // The work block first, while the heap's large free piece is whole
  // (XOReader CLAUDE.md pitfall 3); then the fonts. Sizes for CrossPoint,
  // which leaves about 149 KB free when a book opens (XOReader spike: 200 KB).
  xo::ArenaBudget budget;
  // Book open, layout and image decode run in CrossPoint's lent frame buffer
  // (48 KB). The work block (24 KB) stays: the page data and the glyph store
  // while a page is drawn, the page index and the XML parser during a
  // layout. The book data and the stylesheet (20-35 KB, sized to the book)
  // live only during an open, a layout or an image decode.
  budget.book = 0;
  budget.layout = 0;
  budget.render = 24 * 1024;
  budget.sheet = 32 * 1024;  // a cap: the sheet goes into the book block when it fits
  budget.index = 8 * 1024;  // the page index of one chapter being laid out: 768 pages
  budget.glyph = 0;
  reader_->setBudget(budget);
  // Each large block must fit in one free heap piece (+1 KB), or the open
  // fails with an error: an allocation failure would abort.
  reader_->setAllocCheck([](size_t bytes) {
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const bool ok = largest >= bytes + 1024;
    LOG_INF("XO", "[MEM] block %u B: %s (free %u, largest piece %u)", static_cast<unsigned>(bytes),
            ok ? "fits" : "DOES NOT FIT", static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(largest));
    return ok;
  });
  logHeap("engine objects");
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < budget.render + 1024) {
    LOG_ERR("XO", "not enough memory: no free piece of %u B", static_cast<unsigned>(budget.render));
    return false;
  }
  if (!reader_->reserveWorkBlock()) return false;
  logHeap("work block");

  int count = 0;
  HalFile dir = Storage.open(kFontDir);
  if (dir && dir.isDirectory()) {
    for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
      char name[96] = {};
      f.getName(name, sizeof(name));
      const size_t n = strlen(name);
      if (n < 8 || strcmp(name + n - 7, ".cpfont") != 0) continue;
      auto* source = new SdFontFile(std::move(f), std::string(kFontDir) + "/" + name);
      if (!source->contiguous()) LOG_ERR("XO", "[FONT] %s is fragmented: reads are slow", name);
      if (fonts_->addFile(name, std::unique_ptr<xo::FontFileSource>(source))) ++count;
    }
  }
  std::string error;
  if (count == 0 || !fonts_->finish(&error)) {
    LOG_ERR("XO", "no .cpfont family in %s (%s)", kFontDir, error.c_str());
    return false;
  }
  fonts_->releaseFiles();  // each opens again on its first read
  logHeap("font files closed");
  logHeap("fonts");
  // Still needed: the book data and the stylesheet (at least about 20 KB).
  {
    const size_t need = 20 * 1024;
    const size_t freeNow = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (freeNow < need + 2 * 1024) {
      LOG_ERR("XO", "not enough memory: %u B free, need %u B", static_cast<unsigned>(freeNow),
              static_cast<unsigned>(need));
      return false;
    }
  }
  if (!files_->book.open(epubPath)) {
    LOG_ERR("XO", "cannot open %s", epubPath.c_str());
    return false;
  }
  char dirName[64];
  snprintf(dirName, sizeof(dirName), "%s/%08x", kCacheRoot, static_cast<unsigned>(fnv1a(epubPath)));
  Storage.ensureDirectoryExists(kCacheRoot);
  if (!files_->cache.init(dirName)) {
    LOG_ERR("XO", "cannot create %s", dirName);
    return false;
  }

  reader_->useFonts(fonts_.get());
  xo::Options options;
  options.sizePt = layout.sizePt;
  options.antialias = false;
  // One-pass drawing: the last 18 KB of the work block keep glyph bitmaps
  // from page to page (no draw list).
  options.keptGlyphStore = 18 * 1024;  // 14 KB of glyphs + 4 KB index; front 6 KB: page data
  options.leanMemory = true;
  options.hyphenate = layout.hyphenate;
  options.align = layout.align;
  options.lineHeight = layout.lineHeight;
  options.marginTop = layout.marginTop;
  options.marginRight = layout.marginRight;
  options.marginBottom = layout.marginBottom;
  options.marginLeft = layout.marginLeft;
  // CrossPoint builds without exceptions: a failed allocation in the engine
  // aborts. XOReaderBook::get frees the previous book first to avoid that.
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_,
                         [&] { opened = reader_->openWith(files_->book, files_->cache, options, &error); });
  logHeap("after open");
  if (!opened) {
    LOG_ERR("XO", "open failed: %s", error.c_str());
    return false;
  }
  LOG_INF("XO", "opened %s: %u chapters, %d font files", epubPath.c_str(),
          static_cast<unsigned>(reader_->chapterCount()), count);
  return true;
}

void XoReaderBook::trimMemory() {
  fonts_->releaseStyles();
  fonts_->releaseFiles();
  logHeap("font memory trimmed");
}

uint32_t XoReaderBook::layoutChapter(size_t index, GfxRenderer& renderer) {
  // As CrossPoint before a chapter build: when free memory is low, unload
  // the font tables first (a layout loads up to 6, 2.6 KB each).
  constexpr size_t kLayoutMinFree = 48 * 1024;
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kLayoutMinFree) trimMemory();
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  const xo::ChapterInfo* infoPtr = nullptr;
  withFrameBufferScratch(renderer, *reader_, [&] { infoPtr = &reader_->layoutChapter(index); });
  const xo::ChapterInfo& info = *infoPtr;
  const xo::LayoutStats& st = reader_->layoutStats();
  LOG_INF("XO", "[LAYOUT] ch %u: %u pages in %u ms (book data %u, unzip %u, layout %u ms), peak %u B (frame buffer), own "
          "buffers %u B, XML pool %u B + heap %u B, status %d",
          static_cast<unsigned>(index), static_cast<unsigned>(info.pages), static_cast<unsigned>(millis() - t0),
          static_cast<unsigned>(st.loadMs), static_cast<unsigned>(st.extractMs), static_cast<unsigned>(st.layoutMs),
          static_cast<unsigned>(st.layoutHighWater), static_cast<unsigned>(st.bufferHighWater),
          static_cast<unsigned>(st.xmlPoolPeak), static_cast<unsigned>(st.xmlHeapPeak),
          static_cast<int>(info.status));
  logHeap("after layout");
  logIo("layout", io0, fs0, fonts_->stats());
  return info.pages;
}

bool XoReaderBook::drawPage(GfxRenderer& renderer, size_t index, uint32_t page) {
  if (renderer.getFrameBuffer() == nullptr) return false;
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  // The page open decodes new images (once, to a file) in the lent frame
  // buffer; then the buffer is cleared for the page.
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
  if (!opened) return false;
  renderer.clearScreen();
  uint8_t* fb = renderer.getFrameBuffer();
  // The X4 panel frame: 800 x 480, 1 bit per pixel; the page is portrait.
  FrameTarget target{fb, 800, 480, 100, FrameFormat::X4Sharp, FrameRotation::Portrait};
  const auto status = reader_->drawOpenPage(target);
  const size_t storeUsed = fonts_->pageStoreUsed(), storeCap = fonts_->pageStoreCap();
  reader_->endPage();
  logHeap("after draw");
  logIo("draw", io0, fs0, fonts_->stats());
  LOG_DBG("XO", "[PAGE] ch %u p %u drawn in %u ms, glyph store %u/%u B", static_cast<unsigned>(index),
          static_cast<unsigned>(page + 1), static_cast<unsigned>(millis() - t0), static_cast<unsigned>(storeUsed),
          static_cast<unsigned>(storeCap));
  return status == freeink::book::BookStatus::Ok;
}

#endif  // XO_ENGINE
