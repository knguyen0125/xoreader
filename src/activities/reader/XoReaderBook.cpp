#include "XoReaderBook.h"

#if XO_ENGINE

#include <FlashBlobCache.h>
#include <BuildScratch.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <render/PageRenderer.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

#include "XoOnePiece.h"
#include "XoScriptFonts.h"
#include "XoTextBook.h"
#include "XoTtfFont.h"
#include "XoUiFont.h"
#include "cache_names.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

using freeink::book::BookSource;
using freeink::book::CacheStorage;
using freeink::book::FrameFormat;
using freeink::book::FrameRotation;
using freeink::book::FrameTarget;

// The engine's fonts: the .cpfont family copied to the SD card by
// scripts/stage-x4-sd.sh in the XOReader repo.
constexpr const char* kCacheRoot = "/.crosspoint/xo";

// Time and count of SD access by kind, for the [LAYOUT] and [PAGE] logs.
struct IoStat {
  uint32_t count = 0;
  uint32_t us = 0;
};
struct IoStats {
  IoStat font, book, cacheRead, cacheWrite, swapOut, swapIn;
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
    // markContiguous() comes with the first read: it walks along the chain of
    // the file, 0.4 s for a family with 13 sizes.
  }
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
  // The shaping tables of an Indic font (up to 97 KB): a copy in flash, the
  // same one that CrossPoint uses for its menus. It costs no heap.
  const uint8_t* map(uint32_t offset, uint32_t len, uint32_t key) override {
    struct From {
      SdFontFile* file;
      uint32_t offset;
    } from{this, offset};
    return FlashBlobCache::acquire(
        key, len,
        [](void* ctx, uint32_t at, uint8_t* buf, uint32_t n) {
          const From& f = *static_cast<From*>(ctx);
          return f.file->readAt(f.offset + at, buf, n) == static_cast<int32_t>(n);
        },
        &from);
  }
  void unmap(const uint8_t* data) override { FlashBlobCache::release(const_cast<uint8_t*>(data)); }
  void release() override {
    if (file_) file_.close();
    file_ = HalFile();  // frees the handle's memory too
  }

 private:
  HalFile file_;
  std::string path_;
  uint32_t size_ = 0;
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
    closeRead(name);
    return Storage.remove(path(name).c_str());
  }
  int64_t fileSize(const char* name) override {
    if (ReadFile* open = opened(name)) return static_cast<int64_t>(open->file.fileSize());
    HalFile f = Storage.open(path(name).c_str(), O_RDONLY);
    return f ? static_cast<int64_t>(f.fileSize()) : -1;
  }
  int32_t readAt(const char* name, uint32_t offset, void* dst, uint32_t len) override {
    IoTimer t(gIo.cacheRead);
    ReadFile* r = opened(name);
    if (r == nullptr) {
      r = &reads_[0];
      for (ReadFile& other : reads_) {
        if (other.lastUse < r->lastUse) r = &other;
      }
      r->close();
      r->file = Storage.open(path(name).c_str(), O_RDONLY);
      LOG_DBG("XO", "[MEM] reading %s: free %u", name,
              static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
      if (!r->file) return -1;
      r->name = name;
    }
    r->lastUse = ++useClock_;
    if (!r->file.seekSet(offset)) return -1;
    return r->file.read(dst, len);
  }
  // Each search by name costs 10-20 ms: a temporary file and its renaming
  // took 75 of the 95 ms of a small image.
  bool beginWriteNew(const char* name) override {
    closeRead(name);
    const std::string to = path(name);
    writeFile_ = Storage.open(to.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    if (!writeFile_) {  // the first file of its folder
      Storage.ensureDirectoryExists(to.substr(0, to.rfind('/')).c_str());
      writeFile_ = Storage.open(to.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    }
    if (!writeFile_) return beginWrite(name);
    writeName_ = name;
    tmpName_ = nullptr;
    return true;
  }
  bool beginWrite(const char* name) override {
    writeName_ = name;
    for (const char* tmp : {"write.tmp", "write2.tmp"}) {  // the second one if the first cannot be written
      tmpName_ = tmp;
      Storage.remove(path(tmp).c_str());
      writeFile_ = Storage.open(path(tmp).c_str(), O_RDWR | O_CREAT | O_TRUNC);
      if (writeFile_) {
        LOG_INF("XO", "[MEM] start of writing %s: free %u", name,
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
        return true;
      }
    }
    return false;
  }
  bool write(const void* data, uint32_t len) override {
    IoTimer t(gIo.cacheWrite);
    return writeFile_ && writeFile_.write(data, len) == len;
  }
  bool endWrite() override {
    if (!writeFile_) return false;
    if (tmpName_ == nullptr) {
      writeFile_.flush();
      return writeFile_.close();
    }
    // Before the layout frees its memory: what a chapter needs.
    LOG_INF("XO", "[MEM] end of writing %s: free %u, largest %u", writeName_.c_str(),
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    writeFile_.flush();
    if (!writeFile_.close()) return false;
    closeRead(writeName_.c_str());  // the old file with this name
    const std::string to = path(writeName_.c_str()), from = path(tmpName_);
    Storage.remove(to.c_str());
    if (Storage.rename(from.c_str(), to.c_str())) return true;
    // The first file of its folder.
    Storage.ensureDirectoryExists(to.substr(0, to.rfind('/')).c_str());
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
  // A paused layout (xo::Reader): its page file is cut back to go on, and its
  // memory waits in one file for all books. The file keeps its size, so later
  // swaps write over it without new FAT entries.
  bool rewindWrite(uint32_t size) override {
    return writeFile_ && writeFile_.truncate(size) && writeFile_.seekSet(size);
  }
  bool swapOut(uint32_t offset, const void* data, uint32_t len) override {
    IoTimer t(gIo.swapOut);
    return openSwap() && swapFile_.seekSet(offset) && swapFile_.write(data, len) == len;
  }
  bool swapIn(uint32_t offset, void* dst, uint32_t len) override {
    IoTimer t(gIo.swapIn);
    return openSwap() && swapFile_.seekSet(offset) && swapFile_.read(dst, len) == static_cast<int>(len);
  }

 private:
  bool openSwap() {
    if (!swapFile_) swapFile_ = Storage.open((std::string(kCacheRoot) + "/swap.bin").c_str(), O_RDWR | O_CREAT);
    return static_cast<bool>(swapFile_);
  }
  std::string path(const char* name) const { return dir_ + "/" + xo::cacheFilePath(name); }
  // The files read last stay open (about 0.6 KB each): the book's index, a
  // page file and an unzipped file. To open one again means a search by name,
  // which takes 100 ms in a folder with 750 files.
  struct ReadFile {
    HalFile file;
    std::string name;
    uint32_t lastUse = 0;
    void close() {
      if (file) file.close();  // HalFile asserts on close() when it was never opened
      file = HalFile();
      name.clear();
      lastUse = 0;
    }
  };
  ReadFile* opened(const char* name) {
    for (ReadFile& r : reads_) {
      if (r.file && r.name == name) return &r;
    }
    return nullptr;
  }
  void closeRead(const char* name) {
    if (ReadFile* r = opened(name)) r->close();
  }
  ReadFile reads_[3];
  uint32_t useClock_ = 0;
  std::string dir_;
  std::string writeName_;
  const char* tmpName_ = "";
  HalFile writeFile_;
  HalFile swapFile_;
};

std::unique_ptr<XoReaderBook> gBook;

// The cache folder of a book. `old`: until 2026-12-23, with all files in one folder.
std::string bookFolder(const std::string& epubPath, const bool old = false) {
  char name[16];
  snprintf(name, sizeof(name), "%08x", static_cast<unsigned>(fnv1a(epubPath)));
  return std::string(kCacheRoot) + (old ? "/" : "/b/") + name;
}

// Moves the files of the old folder to their new places, once: a prepared book
// stays prepared. After a power loss, the next open moves the others.
void moveOldFolder(const std::string& from, const std::string& to, GfxRenderer& renderer) {
  HalFile dir = Storage.open(from.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) return;
  const uint32_t t0 = millis();
  unsigned moved = 0, left = 0;
  for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (moved + left == 0) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    char name[96];
    if (f.isDirectory() || f.getName(name, sizeof(name)) == 0) {
      ++left;
      continue;
    }
    const std::string path = to + "/" + xo::cacheFilePath(name);
    bool ok = f.rename(path.c_str());
    if (!ok && !Storage.exists(path.c_str())) {
      Storage.ensureDirectoryExists(path.substr(0, path.rfind('/')).c_str());
      ok = f.rename(path.c_str());
    }
    // A file that is in both places can be the same one, from a power loss
    // during its move. Then the old one must not be deleted: they share their data.
    ++(ok ? moved : left);
  }
  dir.close();
  if (left == 0) Storage.rmdir(from.c_str());
  LOG_INF("XO", "[CACHE] moved %u files to %s in %u ms, %u left", moved, to.c_str(),
          static_cast<unsigned>(millis() - t0), left);
}

// One log line: SD access since `before`, and font cache misses since `fb`.
void logIo(const char* what, const IoStats& before, const xo::CpFamily::Stats& fb, const xo::CpFamily::Stats& fa) {
  const auto d = [](const IoStat& a, const IoStat& b) {
    return std::make_pair(a.count - b.count, (a.us - b.us) / 1000);
  };
  const auto f = d(gIo.font, before.font), b = d(gIo.book, before.book), r = d(gIo.cacheRead, before.cacheRead),
             w = d(gIo.cacheWrite, before.cacheWrite);
  LOG_INF("XO",
          "[IO] %s: font %u reads %u ms, book %u reads %u ms, cache read %u/%u ms, write %u/%u ms; "
          "font reads for tables %u, classes %u, kerning %u, records %u, images %u; tables loaded %u times; "
          "words shaped %u in %u ms, kept %u",
          what, f.first, f.second, b.first, b.second, r.first, r.second, w.first, w.second, fa.byKind[0] - fb.byKind[0],
          fa.byKind[1] - fb.byKind[1], fa.byKind[2] - fb.byKind[2], fa.byKind[3] - fb.byKind[3],
          fa.byKind[4] - fb.byKind[4], fa.layoutLoads - fb.layoutLoads, fa.shaped - fb.shaped,
          (fa.shapingUs - fb.shapingUs) / 1000, fa.shapedKept - fb.shapedKept);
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

namespace {
void setTextOptions(const XoReaderBook::Layout& layout, xo::Options* options) {
  options->sizePt = layout.sizePt;
  options->hyphenate = layout.hyphenate;
  options->align = layout.align;
  options->lineHeight = layout.lineHeight;
  options->bookStyle = layout.bookStyle;
  options->focusReading = layout.focusReading;
  options->vertical = layout.vertical;
  options->dropCaps = layout.dropCaps;
  options->smallCaps = layout.smallCaps;
  options->oldstyleFigures = layout.oldstyleFigures;
  options->ligatures = layout.ligatures;
  options->images = layout.images;
  options->wordSpacingPct = layout.wordSpacingPct;
  options->trackingPct = layout.trackingPct;
  options->indentPct = layout.indentPct;
  options->paragraphGapPct = layout.paragraphGapPct;
}
}  // namespace

// A font that does not load: the reader must know why the text looks different.
static void fontMessage(GfxRenderer& renderer, const std::string& name) {
  GUI.drawPopup(renderer, (std::string(tr(STR_FONT_NOT_LOADED)) + " " + name).c_str());
  vTaskDelay(pdMS_TO_TICKS(1500));
}

XoReaderBook* XoReaderBook::get(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer) {
  Layout wanted = layout;
  wanted.backups = xoScripts::print(layout.fontDir, gBook == nullptr);
  if (gBook && gBook->path_ == epubPath && gBook->layout_ == wanted) return gBook.get();
  gBook.reset();  // free the old book first: its blocks are large
  xoUi::reset();  // the letters of titles come back when one is drawn
  std::unique_ptr<XoReaderBook> book(new (std::nothrow) XoReaderBook());
  if (!book || !book->open(epubPath, wanted, renderer)) return nullptr;
  gBook = std::move(book);
  return gBook.get();
}

void XoReaderBook::close() { gBook.reset(); }

XoReaderBook* XoReaderBook::current() { return gBook.get(); }

void XoReaderBook::freeForOthers() {
  if (gBook && gBook->reader_ && gBook->reader_->paused()) {
    gBook->reader_->dropPaused();
    logHeap("paused layout dropped");
  }
}

void XoReaderBook::deleteCache(const std::string& epubPath) {
  if (gBook) gBook->cacheDeleted_ = true;
  gBook.reset();  // its files are open
  const std::string dirName = bookFolder(epubPath), oldName = bookFolder(epubPath, true);
  if (Storage.exists(oldName.c_str())) Storage.removeDir(oldName.c_str());
  const bool ok = Storage.removeDir(dirName.c_str());
  LOG_INF("XO", "[CACHE] deleted %s: %s", dirName.c_str(), ok ? "ok" : "failed");
}

XoReaderBook::~XoReaderBook() {
  // The next start draws its first page without reading the font files.
  if (!reader_) return;
  reader_->dropPaused();
  if (!cacheDeleted_) reader_->savePageGlyphs();
}

// The backup fonts that a book needed so far: an index that is missing is made
// now, while the most memory is free.
static void readyKinds(const std::string& bookDir, const std::string& mainDir, GfxRenderer& renderer) {
  xo::CpFamily::Asked asked;
  HalFile f = Storage.open((bookDir + "/kinds.bin").c_str(), O_RDONLY);
  if (!f || !f.seekSet(8) || f.read(&asked, sizeof(asked)) != static_cast<int>(sizeof(asked))) return;
  f.close();
  for (uint8_t i = 0; i < asked.count && i < freeink::book::letterKinds::kKinds; ++i) {
    if (asked.kinds[i] >= freeink::book::letterKinds::kKinds) continue;
    XoReaderBook::readyFont(asked.kinds[i], mainDir, renderer);
  }
}

void XoReaderBook::readyFont(const int kind, const std::string& mainDir, GfxRenderer& renderer) {
  const xoScripts::Font font = xoScripts::fontFor(kind, mainDir);
  if (!font.vector || xoTtf::ready(font.dir, {}, renderer)) return;
  xoTtf::makeIndexIfNew(font.dir, {}, renderer);
  if (xoTtf::ready(font.dir, {}, renderer)) return;
  const bool stopped = xoTtf::indexStopped();  // Back: only until the next book opens
  LOG_ERR("XO", "[FONT] %s %s", font.dir.c_str(), stopped ? "was stopped" : "cannot be used");
  if (!stopped) fontMessage(renderer, font.name);
  xoScripts::giveUp(font.dir, stopped);
}

XoReaderBook* XoReaderBook::readyFonts(GfxRenderer& renderer) {
  if (!gBook) return nullptr;
  const uint32_t wanted = gBook->fonts_->fontsWanted();
  const std::string path = gBook->path_;
  const Layout layout = gBook->layout_;
  const size_t chapter = gBook->highlightChapter_;
  std::vector<Range> highlights = std::move(gBook->highlights_);
  close();  // an index needs its memory
  for (int k = 0; k < freeink::book::letterKinds::kKinds; ++k) {
    if ((wanted >> k & 1) != 0) readyFont(k, layout.fontDir, renderer);
  }
  XoReaderBook* book = get(path, layout, renderer);
  if (book != nullptr) book->setHighlights(chapter, std::move(highlights));
  return book;
}

// The engine met the first letter of a kind that the reading font does not have.
// Also during a layout: the page file is open, and memory is short.
std::shared_ptr<xo::TtfFamily> XoReaderBook::openBackup(const std::string& dir, GfxRenderer& renderer) {
  auto family = xoTtf::ready(dir, {}, renderer) ? xoTtf::open(dir, {}, renderer) : nullptr;
  backups_.erase(std::remove_if(backups_.begin(), backups_.end(), [](const auto& b) { return b.expired(); }), backups_.end());
  if (family) {
    family->setInterrupt(stopLetters_);
    backups_.push_back(family);
  }
  return family;
}

xo::CpFamily::KindFont XoReaderBook::addKind(const int kind, GfxRenderer& renderer) {
  using KindFont = xo::CpFamily::KindFont;
  const xoScripts::Font font = xoScripts::fontFor(kind, layout_.fontDir);
  if (font.print == 0) return KindFont::None;
  constexpr size_t kLeave = 28 * 1024;
  const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  // At the opening of a book there is no more memory to win: it would open for ever.
  if (before < kLeave && opening_) noRoom_ = true;
  if (before < kLeave && noRoom_) return KindFont::NoMemory;
  if (before < kLeave || (font.vector && !xoTtf::ready(font.dir, {}, renderer))) {
    LOG_INF("XO", "[FONT] %s for %s: the book must open again", font.name.c_str(), freeink::book::letterKinds::kNames[kind]);
    return KindFont::Later;
  }
  if (!fonts_->beginBackup()) return KindFont::None;
  int added = 0;
  if (font.vector) {
    if (auto family = openBackup(font.dir, renderer)) {
      added = family->addTo(*fonts_, layout_.sizePt, [this, dir = font.dir, &renderer] { return openBackup(dir, renderer); });
      addFontFiles(font.dir, layout_.sizePt);  // the word list
    }
  } else {
    added = addFontFiles(font.dir, layout_.sizePt);
  }
  // One font can be for more than one kind.
  uint32_t same = 0;
  for (int k = 0; k < freeink::book::letterKinds::kKinds; ++k) same |= xoScripts::fontFor(k, layout_.fontDir).dir == font.dir ? 1u << k : 0u;
  fonts_->endBackup(added > 0 ? same : 0);
  LOG_INF("XO", "[FONT] %s for %s: %d sizes, %u B, free %u", font.name.c_str(), freeink::book::letterKinds::kNames[kind], added,
          static_cast<unsigned>(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  return added > 0 ? KindFont::Added : KindFont::None;
}

// The .cpfont files and word lists of a folder.
int xoAddFontFiles(xo::CpFamily& fonts, const std::string& fontDir, const std::function<bool(int pt)>& wanted, std::vector<std::string>* paths) {
  int count = 0;
  HalFile dir;
  if (!fontDir.empty()) dir = Storage.open(fontDir.c_str());
  if (!dir || !dir.isDirectory()) return 0;
  for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[96] = {};
    f.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (name[0] == '.') continue;  // "._name": macOS puts them next to its files
    if (n > 6 && strcmp(name + n - 6, ".words") == 0) {  // where the lines of Thai, Lao, Khmer or Myanmar end
      if (!fonts.addWords(std::unique_ptr<xo::FontFileSource>(new SdFontFile(std::move(f), fontDir + "/" + name)))) {
        LOG_ERR("XO", "[FONT] %s is not a word list", name);
      }
      continue;
    }
#if XO_CPFONT
    if (n < 8 || strcmp(name + n - 7, ".cpfont") != 0) continue;
    const char* mark = strrchr(name, '_');
    if (wanted && !wanted(mark != nullptr ? atoi(mark + 1) : 0)) continue;
    auto* source = new SdFontFile(std::move(f), fontDir + "/" + name);
    if (paths != nullptr) paths->push_back(fontDir + "/" + name);
    if (fonts.addFile(name, std::unique_ptr<xo::FontFileSource>(source))) ++count;
#endif
  }
  return count;
}

int XoReaderBook::addFontFiles(const std::string& fontDir, const int onlyPt) {
  const auto near = [onlyPt](int pt) { return onlyPt == 0 || (pt >= onlyPt - 4 && pt <= onlyPt + 6); };
  return xoAddFontFiles(*fonts_, fontDir, near, &toCheck_);
}

bool XoReaderBook::open(const std::string& epubPath, const Layout& layout, GfxRenderer& renderer) {
  path_ = epubPath;
  layout_ = layout;
  static uint32_t serials = 0;
  serial_ = ++serials;
  logHeap("before open");
  files_.reset(new (std::nothrow) Files());
  fonts_.reset(new (std::nothrow) xo::CpFamily());
  reader_.reset(new (std::nothrow) xo::Reader());
  if (!files_ || !fonts_ || !reader_) return false;
  fonts_->clockUs = []() -> uint32_t { return micros(); };

  // The work block first, while the heap's large free piece is whole
  // (XOReader CLAUDE.md pitfall 3); then the fonts. Sizes for CrossPoint,
  // which leaves about 149 KB free when a book opens (XOReader spike: 200 KB).
  if (layout.ttf) {  // while the most memory is free
    xoTtf::makeIndexIfNew(layout.fontDir, layout.weights, renderer);
    if (!xoTtf::ready(layout.fontDir, layout.weights, renderer)) {
      fontFailed_ = true;
      if (!xoTtf::indexStopped()) fontMessage(renderer, layout.fontDir.substr(layout.fontDir.rfind('/') + 1));
    }
  }
  // Noto Sans takes the place of a font that fails. After an update it has no index
  // either, and behind the work block there is no memory to make one.
  if (!layout.ttf || fontFailed_) xoTtf::makeIndexIfNew(xoTtf::kBuiltIn, {}, renderer);
  readyKinds(bookFolder(epubPath), layout.fontDir, renderer);

  xo::ArenaBudget budget;
  // Book open, layout and image decode run in CrossPoint's lent frame buffer
  // (48 KB). The work block (24 KB) stays: the page data and the glyph store
  // while a page is drawn, the page index and the XML parser during a
  // layout. The book data and the stylesheet (20-35 KB, sized to the book)
  // live only during an open, a layout or an image decode.
  budget.layout = 0;
  budget.render = 24 * 1024;
  budget.sheet = 42 * 1024;  // a cap; the largest of 632 books needs 41 KB, most less than 12
  budget.index = 8 * 1024;   // the page index of one chapter being laid out: 768 pages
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
  reader_->setMemoryLeft([]() -> size_t { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); },
                         []() -> size_t { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); });
  logHeap("engine objects");
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < budget.render + 1024) {
    LOG_ERR("XO", "not enough memory: no free piece of %u B", static_cast<unsigned>(budget.render));
    return false;
  }
  if (!reader_->reserveWorkBlock()) return false;
  logHeap("work block");

  int count = addFontFiles(layout.fontDir);
  // Only with a complete index: to make it here, behind the work block, takes more
  // memory than there is.
  if (count == 0 && xoTtf::ready(layout.fontDir, layout.weights, renderer)) {
    ttf_ = xoTtf::open(layout.fontDir, layout.weights, renderer);
    if (ttf_) count = ttf_->addTo(*fonts_, layout.sizePt);
  }
  if (count == 0) {
    LOG_ERR("XO", "no font in %s", layout.fontDir.c_str());
    if (!fontFailed_) fontMessage(renderer, layout.fontDir.substr(layout.fontDir.rfind('/') + 1));
    fontFailed_ = true;
    ttf_ = xoTtf::open(xoTtf::kBuiltIn, {}, renderer);
    if (ttf_) count = ttf_->addTo(*fonts_, layout.sizePt);
  }
  for (int k = 0; k < freeink::book::letterKinds::kKinds; ++k) {
    const xoScripts::Font font = xoScripts::fontFor(k, layout.fontDir);
    fonts_->setKindFont(k, font.print, font.chosen);
  }
  fonts_->onKind = [this, &renderer](const int kind) { return addKind(kind, renderer); };
  for (int k = 0; k < freeink::book::indicText::kScripts; ++k) {
    uint32_t bytes = 0;
    if (!xoScripts::words(k, &bytes).empty()) fonts_->setWordsPrint(k, bytes | 1u);
  }
  fonts_->onWords = [](const int script) -> std::unique_ptr<xo::FontFileSource> {
    uint32_t bytes = 0;
    const std::string path = xoScripts::words(script, &bytes);
    HalFile f;
    if (!path.empty()) f = Storage.open(path.c_str(), O_RDONLY);
    if (!f) return nullptr;
    LOG_INF("XO", "[FONT] %s", path.c_str());
    return std::unique_ptr<xo::FontFileSource>(new SdFontFile(std::move(f), path));
  };
  std::string error;
  if (count == 0 || !fonts_->finish(&error)) {
    LOG_ERR("XO", "no font (%s)", error.c_str());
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
  const std::string dirName = bookFolder(epubPath);
  Storage.ensureDirectoryExists(dirName.c_str());
  moveOldFolder(bookFolder(epubPath, true), dirName, renderer);
  const std::string file = xoBookFile(epubPath, dirName, [&] { GUI.drawPopup(renderer, tr(STR_INDEXING)); });
  if (file.empty() || !files_->book.open(file)) {
    LOG_ERR("XO", "cannot open %s", epubPath.c_str());
    return false;
  }
  if (!files_->cache.init(dirName)) {
    LOG_ERR("XO", "cannot create %s", dirName.c_str());
    return false;
  }

  reader_->useFonts(fonts_.get());
  xo::Options options;
  setTextOptions(layout, &options);
  options.antialias = false;
  // One-pass drawing: the last 18 KB of the work block keep glyph bitmaps
  // from page to page (no draw list).
  options.keptGlyphStore = 18 * 1024;  // 14 KB of glyphs + 4 KB index; front 6 KB: page data
  options.leanMemory = true;
  options.pageWidth = layout.pageWidth;
  options.pageHeight = layout.pageHeight;
  options.marginTop = layout.marginTop;
  options.marginRight = layout.marginRight;
  options.marginBottom = layout.marginBottom;
  options.marginLeft = layout.marginLeft;
  // CrossPoint builds without exceptions: a failed allocation in the engine
  // aborts. XOReaderBook::get frees the previous book first to avoid that.
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_,
                         [&] {
                           opening_ = true;
                           opened = reader_->openWith(files_->book, files_->cache, options, &error);
                           opening_ = false;
                         });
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

void XoReaderBook::logLayout(const char* what, const size_t index, const uint32_t t0) const {
  const xo::ChapterInfo& info = reader_->chapter(index);
  const xo::LayoutStats& st = reader_->layoutStats();
  LOG_INF("XO",
          "[%s] ch %u: %u%s pages in %u ms (book data %u, unzip %u, layout %u ms)%s, peak %u B (frame buffer), own "
          "buffers %u B, XML pool %u B + heap %u B, status %d, lowest free %u",
          what, static_cast<unsigned>(index), static_cast<unsigned>(info.pages), info.partial ? "+" : "",
          static_cast<unsigned>(millis() - t0), static_cast<unsigned>(st.loadMs), static_cast<unsigned>(st.extractMs),
          static_cast<unsigned>(st.layoutMs), reader_->interrupted() ? " stopped" : "",
          static_cast<unsigned>(st.layoutHighWater), static_cast<unsigned>(st.bufferHighWater),
          static_cast<unsigned>(st.xmlPoolPeak), static_cast<unsigned>(st.xmlHeapPeak), static_cast<int>(info.status),
          static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  if (st.unpackFailed != 0) {
    LOG_ERR("XO", "[%s] ch %u: a file was not unpacked, step %u", what, static_cast<unsigned>(index), st.unpackFailed);
  }
  if (info.pages == 0 && !reader_->interrupted()) LOG_ERR("XO", "[%s] ch %u: NO PAGES", what, static_cast<unsigned>(index));
}

namespace {
// As CrossPoint before a chapter build: when free memory is low, unload the
// font tables first (a layout loads up to 6, 2.6 KB each).
constexpr size_t kLayoutMinFree = 48 * 1024;
// With less than this next to the loaded book data and font tables, no more
// chapters are laid out ahead.
constexpr size_t kAheadMinFree = 12 * 1024;
// The lowest free memory of one piece of work, for its log line (the heap's
// own minimum is of the whole time since the start).
struct LowestFree {
  LowestFree() { heap_caps_monitor_local_minimum_free_size_start(); }
  ~LowestFree() { heap_caps_monitor_local_minimum_free_size_stop(); }
};
// A layout that takes longer than this ends as soon as the page to show
// exists; the rest is laid out while the reader reads.
constexpr uint32_t kEnoughMs = 800;
// The same when a paused layout goes on because the reader is faster: about
// 10 pages, so the next turns do not wait.
constexpr uint32_t kMoreMs = 450;
// About the time of a page and of the start of a layout, to know before a
// layout that it takes too long.
constexpr uint32_t kPageMs = 40;
constexpr uint32_t kStartMs = 350;
}  // namespace

// The glyphs of Chinese or Japanese titles in the status bar and menus: a
// layout needs their memory, and they load again.
static void releaseUiGlyphs(GfxRenderer& renderer) {
  if (auto* fonts = renderer.getFontCacheManager()) fonts->releaseSdFontCaches();
}

bool XoReaderBook::openChapter(GfxRenderer& renderer, const size_t index, const Want& want, const uint32_t limitMs) {
  const auto have = [&] {
    const xo::ChapterInfo& c = reader_->findChapter(index);
    if (!c.laidOut) return false;
    if (!c.partial) return true;
    if (want.all) return false;
    if (!want.id.empty()) return reader_->pageForAnchor(index, want.id.c_str()) >= 0;
    if (want.textAt != kNoChar) return pageForText(index, want) >= 0;
    return c.pages > want.page;
  };
  if (have()) return true;
  const bool toText = !want.all && want.id.empty() && want.textAt != kNoChar;
  const bool toPage = !want.all && want.id.empty() && !toText;
  const bool goesOn = reader_->paused() && reader_->chapter(index).partial;
  const uint32_t made = goesOn ? reader_->chapter(index).pages : 0;
  const uint32_t missing = want.page > made ? want.page - made : 0;
  if (limitMs > 0 && toPage && (goesOn ? 0 : kStartMs) + missing * kPageMs > limitMs) return false;
  releaseUiGlyphs(renderer);
  if (!reader_->paused() && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kLayoutMinFree) trimMemory();
  const LowestFree lowest;
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  reader_->setInterrupt([&] {
    const uint32_t ms = millis() - t0;
    return (limitMs > 0 && ms > limitMs) ||
           (toPage && ms > (goesOn ? kMoreMs : kEnoughMs) && reader_->buildingPages() > want.page + 1);
  });
  withFrameBufferScratch(renderer, *reader_, [&] {
    if (toPage || want.all) {
      reader_->layoutChapter(index);
    } else if (toText) {
      reader_->buildToChar(index, want.textAt, 4);
    } else {
      reader_->buildToAnchor(index, want.id.c_str(), 4);
    }
  });
  reader_->setInterrupt({});
  logLayout("LAYOUT", index, t0);
  logHeap("after layout");
  logIo("layout", io0, fs0, fonts_->stats());
  xoTtf::log(ttf_.get(), "layout");
  return have();
}

int32_t XoReaderBook::pageForText(const size_t index, const Want& want) {
  const int32_t page = reader_->pageForChar(index, want.textAt, want.page);
  const xo::ChapterInfo& c = reader_->findChapter(index);
  return page < 0 && c.laidOut && !c.partial ? static_cast<int32_t>(c.pages) - 1 : page;
}

bool XoReaderBook::prepareChapter(GfxRenderer& renderer, const size_t index, const std::function<bool()>& stop,
                                  const bool images) {
  reader_->findChapter(index);
  if (images ? reader_->prepared(index) : reader_->textPrepared(index)) return true;
  if (!preparing_) {
    releaseUiGlyphs(renderer);
    if (!reader_->paused() && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kLayoutMinFree) trimMemory();
    reader_->beginPrepare();
    preparing_ = true;
  }
  const LowestFree lowest;
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  uint32_t asked = 0;  // the time of the first "yes": how long the work takes to end
  bool done = true;
  withFrameBufferScratch(renderer, *reader_, [&] {
    done = reader_->prepareChapter(
               index,
               [&] {
                 if (asked == 0 && stop()) asked = millis();
                 return asked != 0;
               },
               images) != xo::Reader::Prepared::Stopped;
  });
  logLayout("PREP", index, t0);
  logIo("prep", io0, fs0, fonts_->stats());
  if (gIo.swapIn.count + gIo.swapOut.count > io0.swapIn.count + io0.swapOut.count) {
    LOG_INF("XO", "[PREP] pause: memory back in %u ms, saved in %u ms",
            static_cast<unsigned>((gIo.swapIn.us - io0.swapIn.us) / 1000),
            static_cast<unsigned>((gIo.swapOut.us - io0.swapOut.us) / 1000));
  }
  if (!done) {
    LOG_INF("XO", "[PREP] %s %u ms after the question", reader_->paused() ? "paused" : "stopped",
            static_cast<unsigned>(millis() - asked));
  }
  return done;
}

bool XoReaderBook::lettersAhead(GfxRenderer& renderer, const size_t index, const uint32_t page, const std::function<bool()>& stop,
                                bool* usedScreen) {
  if (!wantsLetters(index, page)) return true;
  constexpr uint32_t kPagesAhead = 4;
  const uint32_t pages = reader_->pagesOf(index), t0 = millis();
  if (lettersOf_ != index || page < lettersFrom_ || page > lettersTo_) {
    lettersOf_ = index;
    lettersFrom_ = lettersTo_ = page;
  }
  bool done = true;
  ttf_->setInterrupt(stop);
  stopLetters_ = stop;
  for (auto& b : backups_) {
    if (const auto f = b.lock()) f->setInterrupt(stop);
  }
  while (lettersTo_ + 1 < pages && lettersTo_ < page + kPagesAhead) {
    if (stop()) {
      done = false;
      break;
    }
    *usedScreen = true;
    bool opened = false;
    withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, lettersTo_ + 1, false); });
    if (opened) reader_->endPage();
    if (stop()) {
      done = false;
      break;
    }
    ++lettersTo_;
  }
  ttf_->setInterrupt({});
  stopLetters_ = {};
  for (auto& b : backups_) {
    if (const auto f = b.lock()) f->setInterrupt({});
  }
  xoTtf::log(ttf_.get(), "pages ahead");
  LOG_DBG("XO", "[TTF] letters up to p %u: %u ms", static_cast<unsigned>(lettersTo_ + 1), static_cast<unsigned>(millis() - t0));
  return done;
}

void XoReaderBook::endPrepare() {
  if (!preparing_) return;
  preparing_ = false;
  const uint32_t t0 = millis();
  reader_->endPrepare();
  LOG_INF("XO", "[PREP] end: %u ms", static_cast<unsigned>(millis() - t0));
  logHeap("after preparation");
}

bool XoReaderBook::prepareAhead(GfxRenderer& renderer, const size_t current, const uint32_t page, const unsigned ahead,
                                const std::function<bool()>& stop, bool* usedScreen) {
  bool lettersOnScreen = false;
  bool done = lettersAhead(renderer, current, page, stop, &lettersOnScreen);
  xo::PreparePlan plan(reader_->chapterCount(), current, ahead, 1, page < 3);
  for (size_t i = plan.next(); i != xo::PreparePlan::kNone && done; i = plan.next()) {
    if (i != current && stop()) {  // a prepared chapter asks nothing, and a book can have hundreds
      done = false;
      break;
    }
    if (i != current && preparing_ && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kAheadMinFree) {
      LOG_INF("XO", "[PREP] not enough memory to lay out ch %u ahead", static_cast<unsigned>(i));
      break;
    }
    done = prepareChapter(renderer, i, stop);
    plan.done(i, reader_->chapter(i).pages);
  }
  *usedScreen = preparing_ || lettersOnScreen;
  endPrepare();
  if (done) done = reader_->removeOldPages(stop);
  while (done && !toCheck_.empty()) {
    if (stop()) return false;
    HalFile f = Storage.open(toCheck_.back().c_str(), O_RDONLY);
    if (f && !f.markContiguous()) {
      LOG_INF("XO", "[FONT] %s is in many pieces: reads are slow", toCheck_.back().c_str());
      inPieces_.push_back(toCheck_.back());
    }
    if (f) f.close();
    toCheck_.pop_back();
  }
  if (done && !inPieces_.empty()) {
    *usedScreen = true;
    done = joinFonts(renderer, stop);
  }
  return done && xoScripts::check(stop);
}

namespace {
struct SdCard {
  using File = HalFile;
  HalFile open(const char* path, const oflag_t mode) { return Storage.open(path, mode); }
  bool exists(const char* path) { return Storage.exists(path); }
  bool remove(const char* path) { return Storage.remove(path); }
};
}  // namespace

bool XoReaderBook::joinFonts(GfxRenderer& renderer, const std::function<bool()>& stop) {
  GfxRenderer::FrameBufferLoan loan(renderer);
  size_t size = 0;
  uint8_t* buffer = buildscratch::claim(32 * 1024, &size);
  if (buffer == nullptr) return true;
  SdCard card;
  XoOnePiece<SdCard> work(card);
  while (!inPieces_.empty()) {
    const std::string& path = inPieces_.back();
    const uint32_t t0 = millis();
    const auto result = work.copy(path, buffer, static_cast<uint32_t>(size), stop);
    using Result = XoOnePiece<SdCard>::Result;
    LOG_INF("XO", "[FONT] copy of %s: %s, %u ms", path.c_str(),
            result == Result::Done      ? "waits for the next start"
            : result == Result::Stopped ? "goes on later"
                                        : "not possible",
            static_cast<unsigned>(millis() - t0));
    if (result == Result::Stopped) break;
    inPieces_.pop_back();
  }
  buildscratch::release(buffer);
  loan.end();
  return inPieces_.empty();
}

void XoReaderBook::fontsAtStart() {
  SdCard card;
  const uint32_t t0 = millis();
  if (XoOnePiece<SdCard>(card).atStart()) {
    LOG_INF("XO", "[FONT] font files are in one piece now: %u ms", static_cast<unsigned>(millis() - t0));
  }
}

FrameTarget XoReaderBook::frame(const GfxRenderer& renderer, const FrameFormat format) const {
  FrameRotation rotation = FrameRotation::Portrait;
  switch (renderer.getOrientation()) {
    case GfxRenderer::Portrait:
      break;
    case GfxRenderer::PortraitInverted:
      rotation = FrameRotation::PortraitInverted;
      break;
    case GfxRenderer::LandscapeClockwise:
      rotation = FrameRotation::UpsideDown;
      break;
    case GfxRenderer::LandscapeCounterClockwise:
      rotation = FrameRotation::None;
      break;
  }
  FrameTarget target{renderer.getFrameBuffer(), 800, 480, 100, format, rotation};
  target.dotImages = layout_.dotImages;
  return target;
}

bool XoReaderBook::drawPage(GfxRenderer& renderer, size_t index, uint32_t page, const bool base,
                            const bool grays, const std::function<void(bool)>& early) {
  grayPageOpen_ = false;
  if (renderer.getFrameBuffer() == nullptr) return false;
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  // The page open decodes new images (once, to a file) in the lent frame
  // buffer; then the buffer is cleared for the page.
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page, !early); });
  if (opened && early && !reader_->missingImages().empty()) {
    // About 0.15 s for each image, and 1.5 s for the points of a full page.
    uint32_t ms = 0;
    std::vector<Box> frames;
    for (const auto* image : reader_->missingImages()) {
      ms += 150 + static_cast<uint32_t>(image->width) * image->height / 200;
      frames.push_back({image->x, image->y, static_cast<int16_t>(image->width), static_cast<int16_t>(image->height)});
    }
    const bool show = ms > 700;
    const auto draw = [&] {
      renderer.clearScreen();
      reader_->drawOpenPage(frame(renderer, FrameFormat::X4Sharp), xo::Reader::Parts::TextOnly);
      for (const Box& b : frames) renderer.drawRect(b.x, b.y, b.width, b.height, true);
    };
    if (show) {
      draw();
      early(true);
      LOG_DBG("XO", "[PAGE] ch %u p %u shows without %u images after %u ms", static_cast<unsigned>(index),
              static_cast<unsigned>(page + 1), static_cast<unsigned>(frames.size()), static_cast<unsigned>(millis() - t0));
    }
    reader_->endPage();
    withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
    if (opened && show) {  // the next refresh must know what the screen shows
      draw();
      early(false);
      renderer.waitRefreshComplete();
      renderer.cleanupGrayscaleWithFrameBuffer();
    }
  }
  if (!opened) return false;
  renderer.clearScreen();
  FrameTarget target = frame(renderer, base ? FrameFormat::X4Bw : FrameFormat::X4Sharp);
  if (linesTo_ > linesFrom_) reader_->hideLinesOutside(linesFrom_, linesTo_);
  const auto status = reader_->drawOpenPage(target);
  readLinks();
  drawnTextAt_ = reader_->openPageData().firstChar;
  drawnTextFrom_ = reader_->openPageData().charStart;
  drawnTextEnd_ = reader_->openPageEnd();
  drawnImages_ = reader_->openPageHasImages();
  drawnToLeft_ = reader_->openPageGoesLeft();
  drawnVertical_ = reader_->openPageData().vertical;
  drawHighlights(renderer, index);
  const size_t storeUsed = fonts_->pageStoreUsed(), storeCap = fonts_->pageStoreCap();
  grayPageOpen_ = grays && (base || drawnImages());
  if (!grayPageOpen_) {
    reader_->endPage();
  }
  logHeap("after draw");
  xoTtf::log(ttf_.get(), "page");
  logIo("draw", io0, fs0, fonts_->stats());
  LOG_DBG("XO", "[PAGE] ch %u p %u drawn in %u ms, glyph store %u/%u B", static_cast<unsigned>(index),
          static_cast<unsigned>(page + 1), static_cast<unsigned>(millis() - t0), static_cast<unsigned>(storeUsed),
          static_cast<unsigned>(storeCap));
  return status == freeink::book::BookStatus::Ok;
}

void XoReaderBook::drawPageGrays(GfxRenderer& renderer, const size_t index, const bool text,
                                 const std::function<void()>& drawOver, const std::function<bool()>& pressed) {
  if (!grayPageOpen_) {
    renderer.waitRefreshComplete();
    renderer.cleanupGrayscaleWithFrameBuffer();
    return;
  }
  grayPageOpen_ = false;
  const uint32_t t0 = millis();
  FrameTarget target = frame(renderer, FrameFormat::X4GrayLsb);
  bool drawn = false;
  const auto plane = [&](const FrameFormat format) {
    drawn = true;
    target.format = format;
    renderer.clearScreen(0x00);
    reader_->drawOpenPage(target, text ? xo::Reader::Parts::All : xo::Reader::Parts::ImagesOnly);
  };
  // The black and white refresh can still run: the X4 has its data. Both
  // planes are drawn meanwhile. The first one waits in pieces of 8 KB, or, with
  // too little memory, it is drawn after the refresh.
  constexpr uint32_t kHeapLeft = 30000;
  bool kept = false;
  bool stop = pressed();
  if (!stop && display.refreshBusy() && ESP.getFreeHeap() >= renderer.getBufferSize() + kHeapLeft) {
    plane(FrameFormat::X4GrayMsb);
    kept = renderer.storeBwBuffer();
    stop = pressed();
  }
  if (!stop) {
    plane(FrameFormat::X4GrayLsb);
    while (!(stop = pressed()) && display.refreshBusy()) delay(2);
  }
  const uint32_t t1 = millis();
  uint32_t t2 = t1;
  if (!stop) {
    renderer.waitRefreshComplete();
    t2 = millis();
    renderer.copyGrayscaleLsbBuffers();
    if (kept) {
      renderer.restoreBwBuffer(false);  // the first plane
      kept = false;
    } else {
      plane(FrameFormat::X4GrayMsb);
    }
    renderer.copyGrayscaleMsbBuffers();
  }
  const uint32_t t3 = millis();
  if (!stop) renderer.displayGrayBuffer();
  const uint32_t t4 = millis();
  if (kept) renderer.restoreBwBuffer(false);  // frees it
  if (drawn) {
    target.format = text ? FrameFormat::X4Bw : FrameFormat::X4Sharp;
    renderer.clearScreen();
    reader_->drawOpenPage(target);
    drawHighlights(renderer, index);
  }
  reader_->endPage();
  if (drawn) drawOver();
  renderer.waitRefreshComplete();
  renderer.cleanupGrayscaleWithFrameBuffer();
  LOG_DBG("XO", "[PAGE] grays of %s: %sbefore the refresh ended %u ms, planes %u ms, refresh %u ms, restore %u ms",
          text ? "the page" : "images", stop ? "stopped, " : "", static_cast<unsigned>(t2 - t0),
          static_cast<unsigned>(t3 - t2), static_cast<unsigned>(t4 - t3), static_cast<unsigned>(millis() - t4));
}

void XoReaderBook::readLinks() {
  links_.clear();
  const freeink::book::Page& page = reader_->openPageData();
  for (uint16_t i = 0; i < page.linkCount; ++i) {
    const freeink::book::PageLink& l = page.links[i];
    const char* file = l.target != nullptr ? l.target : "";
    const char* id = l.fragment != nullptr ? l.fragment : "";
    if ((file[0] == 0 && id[0] == 0) || strstr(file, "://") != nullptr || strncmp(file, "mailto:", 7) == 0) continue;
    if (!links_.empty() && links_.back().file == file && links_.back().id == id) continue;
    links_.push_back({file, id, l.x, l.y, static_cast<int16_t>(l.width), static_cast<int16_t>(l.height)});
  }
}

XoReaderBook::PageWords XoReaderBook::pageWords(GfxRenderer& renderer, size_t index, uint32_t page) {
  PageWords words;
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
  if (!opened) return words;
  {
    std::vector<xo::Reader::PageWord> found;
    reader_->openPageWords(&found);
    words.words.reserve(found.size());
    words.text.reserve(found.size() * 6);
    for (const auto& w : found) {
      if (words.text.size() > 0xFF00) break;  // textAt has 16 bits; a page has about 1 KB
      words.words.push_back({w.x, w.baselineY, w.width, w.sizePx, w.height, static_cast<uint16_t>(words.text.size()), w.hyphen,
                             w.from, w.to});
      words.text += reader_->openPageWordText(w);
      words.text += '\0';
    }
  }
  reader_->endPage();
  LOG_INF("XO", "[PANEL] %u words, %u B of text", static_cast<unsigned>(words.words.size()),
          static_cast<unsigned>(words.text.size()));
  logHeap("page words");
  return words;
}

// One box for the marked words of a line, spaces between them too.
void XoReaderBook::drawHighlights(GfxRenderer& renderer, const size_t index) {
  if (highlights_.empty() || index != highlightChapter_) return;
  const uint32_t from = reader_->openPageData().charStart, end = reader_->openPageEnd();
  if (std::none_of(highlights_.begin(), highlights_.end(),
                   [&](const Range& r) { return r.first < end && r.second > from; })) {
    return;
  }
  std::vector<xo::Reader::PageWord> words;
  reader_->openPageWords(&words);
  Box box{};
  size_t range = SIZE_MAX;
  const auto flush = [&] {
    if (box.width > 0) {
      renderer.fillRectDither(box.x, box.y, box.width, box.height, Color::LightGray, GfxRenderer::DitherMode::PreserveInk);
    }
    box = Box{};
  };
  for (const auto& w : words) {
    size_t found = SIZE_MAX;
    for (size_t k = 0; k < highlights_.size() && w.from < w.to; ++k) {
      if (w.from < highlights_[k].second && w.to > highlights_[k].first) {
        found = k;
        break;
      }
    }
    const int16_t y = static_cast<int16_t>(w.baselineY - w.sizePx * 7 / 8);
    if (w.height > 0) {  // a vertical line: the next word is below
      const bool below = found == range && box.width > 0 && w.x - 2 == box.x && y >= box.y && y - (box.y + box.height) < w.sizePx * 3;
      if (!below) flush();
      range = found;
      if (found == SIZE_MAX) continue;
      if (box.width == 0) box = {static_cast<int16_t>(w.x - 2), y, static_cast<int16_t>(w.width + 4), 0};
      box.height = static_cast<int16_t>(y + w.height - box.y);
      continue;
    }
    const int16_t height = static_cast<int16_t>(w.sizePx * 7 / 8 + w.sizePx / 3);
    // In Hebrew text the next word is at the left.
    const bool toLeft = w.x < box.x && box.x - (w.x + w.width) < w.sizePx * 3;
    if (found != range || box.width == 0 || y != box.y || (w.x < box.x && !toLeft)) flush();
    range = found;
    if (found == SIZE_MAX) continue;
    if (box.width == 0) {
      const int16_t x = std::max<int16_t>(static_cast<int16_t>(w.x - 2), 0);
      box = {x, y, static_cast<int16_t>(w.x + w.width + 2 - x), height};
    } else {
      const int16_t x = std::max<int16_t>(std::min<int16_t>(box.x, static_cast<int16_t>(w.x - 2)), 0);
      const int right = std::max(box.x + box.width, w.x + w.width + 2);
      box.x = x;
      box.width = static_cast<int16_t>(right - x);
    }
  }
  flush();
}

bool XoReaderBook::clipText(GfxRenderer& renderer, const size_t index, const uint32_t first, const uint32_t last,
                            uint32_t* from, uint32_t* to, const size_t limit, std::string* out) {
  bool goesOn = true;  // no space before the first text
  for (uint32_t page = first; page <= last; ++page) {
    bool opened = false;
    withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
    if (!opened) return false;
    if (page == first || page == last) reader_->openPageWiden(from, to);
    std::string text;
    const bool cut = reader_->openPageText(*from, *to, &text, true);  // a new line for each paragraph
    reader_->endPage();
    if (text.empty()) continue;
    if (out->size() + text.size() + 1 > limit) return false;
    if (out->empty()) text.erase(0, text.find_first_not_of('\n'));
    if (!goesOn && text[0] != '\n') *out += ' ';
    *out += text;
    goesOn = cut;
  }
  return true;
}

bool XoReaderBook::pageText(GfxRenderer& renderer, const size_t index, const uint32_t page, const uint32_t from,
                            const uint32_t to, std::string* out) {
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
  if (!opened) return false;
  const bool goesOn = reader_->openPageText(from, to, out);
  reader_->endPage();
  return goesOn;
}

void XoReaderBook::placePanel(const Box& mark, int bottom) {
  constexpr int16_t kMaxHeight = 440;
  mark_ = mark;
  place_ = xo::Reader::placePanel(mark.y, static_cast<int16_t>(mark.y + mark.height), 12,
                                  static_cast<int16_t>(bottom - 7), kMaxHeight);
}

void XoReaderBook::drawMark(GfxRenderer& renderer, const Box& b) {
  renderer.fillRectDither(b.x, b.y, b.width, b.height, Color::LightGray, GfxRenderer::DitherMode::PreserveInk);
  renderer.drawRect(b.x, b.y, b.width, b.height, true);
}

xo::Reader::PanelBox XoReaderBook::panelBox() const {
  xo::Reader::PanelBox box;
  box.width = layout_.pageWidth;
  box.height = place_.maxHeight;
  box.marginX = std::max<int16_t>(layout_.marginLeft, 20);
  box.sizePt = layout_.sizePt > 12 ? layout_.sizePt - 2 : layout_.sizePt;
  return box;
}

xo::Reader::NoteResult XoReaderBook::openNote(GfxRenderer& renderer, size_t index, const std::string& file,
                                              const std::string& id) {
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  std::string error;
  auto result = xo::Reader::NoteResult::Failed;
  withFrameBufferScratch(renderer, *reader_,
                         [&] { result = reader_->openNote(index, file.c_str(), id.c_str(), panelBox(), &error); });
  LOG_INF("XO", "[PANEL] note %s#%s: %u pages in %u ms %s", file.c_str(), id.c_str(),
          static_cast<unsigned>(reader_->panelPages()), static_cast<unsigned>(millis() - t0), error.c_str());
  logHeap("after note layout");
  logIo("note", io0, fs0, fonts_->stats());
  return result;
}

bool XoReaderBook::openText(GfxRenderer& renderer, const std::string& xhtml) {
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  std::string error;
  bool ok = false;
  withFrameBufferScratch(renderer, *reader_, [&] { ok = reader_->openPanelText(xhtml, panelBox(), &error); });
  LOG_INF("XO", "[PANEL] text %u B: %u pages in %u ms %s", static_cast<unsigned>(xhtml.size()),
          static_cast<unsigned>(reader_->panelPages()), static_cast<unsigned>(millis() - t0), error.c_str());
  logHeap("after text layout");
  logIo("text", io0, fs0, fonts_->stats());
  return ok;
}

bool XoReaderBook::layoutSample(GfxRenderer& renderer, const Layout& layout, const char* xhtml, const char* css,
                                const int16_t height) {
  const uint32_t t0 = millis();
  const IoStats io0 = gIo;
  const xo::CpFamily::Stats fs0 = fonts_->stats();
  xo::Options options;
  setTextOptions(layout, &options);
  xo::Reader::PanelBox box;
  box.width = static_cast<int16_t>(renderer.getScreenWidth());
  box.height = height;
  box.marginX = layout.marginLeft;
  box.options = &options;
  if (layout.bookStyle) box.css = css;
  std::string error;
  bool ok = false;
  withFrameBufferScratch(renderer, *reader_, [&] {
    ok = reader_->openPanelText(xhtml, box, &error);
    // Once with the lent memory: then drawSample needs none.
    if (ok && reader_->beginPanelPage(0, 0)) reader_->endPage();
  });
  LOG_INF("XO", "[PANEL] sample: %s in %u ms %s", ok ? "ok" : "failed", static_cast<unsigned>(millis() - t0),
          error.c_str());
  logHeap("after sample");
  logIo("sample", io0, fs0, fonts_->stats());
  return ok;
}

bool XoReaderBook::drawSample(GfxRenderer& renderer, const int16_t top) {
  if (renderer.getFrameBuffer() == nullptr || !reader_->beginPanelPage(0, top)) return false;
  FrameTarget target = frame(renderer, FrameFormat::X4Sharp);
  const auto status = reader_->drawOpenPage(target);
  reader_->endPage();
  return status == freeink::book::BookStatus::Ok;
}

std::string XoReaderBook::folderOf(const std::string& epubPath) { return bookFolder(epubPath); }

bool XoReaderBook::drawPanel(GfxRenderer& renderer, size_t index, uint32_t page, uint32_t panelPage,
                             const char* count) {
  if (renderer.getFrameBuffer() == nullptr) return false;
  const uint32_t t0 = millis();
  // First the panel page alone: new images decode in the lent frame buffer,
  // and a text of one page tells its height.
  bool opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPanelPage(panelPage, 0); });
  if (!opened) return false;
  place_.height = reader_->panelPages() > 1 ? place_.maxHeight : reader_->panelBottom();
  reader_->endPage();
  const int edge = place_.edge(), width = renderer.getScreenWidth(), height = renderer.getScreenHeight();

  const auto target = [&] {
    FrameTarget t = frame(renderer, FrameFormat::X4Sharp);
    t.dotImages = true;  // no gray refresh follows
    return t;
  };
  opened = false;
  withFrameBufferScratch(renderer, *reader_, [&] { opened = reader_->beginPage(index, page); });
  if (!opened) return false;
  renderer.clearScreen();
  // An image is cut at the panel's edge, a text line is not.
  reader_->hideLinesOutside(static_cast<int16_t>(place_.atTop ? edge : 0),
                            static_cast<int16_t>(place_.atTop ? height : edge));
  reader_->drawOpenPage(target());
  reader_->endPage();
  drawMark(renderer, mark_);

  renderer.fillRect(0, place_.atTop ? 0 : edge, width, place_.atTop ? edge : height - edge, false);
  renderer.fillRect(0, edge, width, 2, true);
  const bool more = reader_->panelPages() > 1;
  if (more || count[0] != 0) {
    char pages[40] = "", text[96];
    if (more) {
      snprintf(pages, sizeof(pages), tr(STR_PANEL_PAGE), static_cast<unsigned>(panelPage + 1),
               static_cast<unsigned>(reader_->panelPages()));
    }
    snprintf(text, sizeof(text), " %s%s%s ", pages, more && count[0] != 0 ? ",  " : "", count);
    const int w = renderer.getTextWidth(SMALL_FONT_ID, text);
    const int h = renderer.getLineHeight(SMALL_FONT_ID);
    const int x = width - w - panelBox().marginX;
    renderer.fillRect(x, edge - h / 2, w, h, false);
    renderer.drawText(SMALL_FONT_ID, x, edge - h / 2, text);
  }
  if (!reader_->beginPanelPage(panelPage, place_.textTop())) return false;
  const auto status = reader_->drawOpenPage(target());
  reader_->endPage();
  LOG_INF("XO", "[PANEL] page %u/%u drawn in %u ms (%s)", static_cast<unsigned>(panelPage + 1),
          static_cast<unsigned>(reader_->panelPages()), static_cast<unsigned>(millis() - t0),
          place_.atTop ? "top" : "bottom");
  logHeap("after panel");
  return status == freeink::book::BookStatus::Ok;
}

#endif  // XO_ENGINE
