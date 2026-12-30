#include "XoTtfFont.h"

#if XO_ENGINE

#include <atomic>
#include <Arduino.h>
#include <BuildScratch.h>
#include <FlashBlobCache.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <utility>
#include <vector>

#include "components/UITheme.h"

namespace {

struct Access {
  uint32_t reads = 0, readUs = 0, writes = 0, writeUs = 0;
};
Access gAccess;

class SdTtfFile final : public xo::TtfFile {
 public:
  explicit SdTtfFile(HalFile file) : file_(std::move(file)), size_(static_cast<uint32_t>(file_.fileSize())) {}
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    const uint32_t t0 = micros();
    const int32_t n = file_.seekSet(offset) ? file_.read(dst, len) : -1;
    ++gAccess.reads;
    gAccess.readUs += micros() - t0;
    return n;
  }
  bool writeAt(uint32_t offset, const void* src, uint32_t len) override {
    const uint32_t t0 = micros();
    bool ok = true;
    if (offset > size_) {  // SdFat does not go behind the end
      static constexpr uint8_t kZero[64] = {};
      ok = file_.seekSet(size_);
      while (ok && size_ < offset) {
        const uint32_t n = std::min<uint32_t>(sizeof(kZero), offset - size_);
        ok = file_.write(kZero, n) == n;
        size_ += n;
      }
    }
    ok = ok && file_.seekSet(offset) && file_.write(src, len) == len;
    if (ok) size_ = std::max(size_, offset + len);
    ++gAccess.writes;
    gAccess.writeUs += micros() - t0;
    return ok;
  }
  uint32_t size() override { return size_; }
  bool sync() override {
    const uint32_t t0 = micros();
    file_.flush();
    gAccess.writeUs += micros() - t0;
    return true;
  }

 private:
  HalFile file_;
  uint32_t size_;
};

// The fonts in the firmware (platformio.ini: board_build.embed_files).
extern "C" {
extern const uint8_t kNotoSans[] asm("_binary_xoreader_fonts_builtin_NotoSans_ttf_start");
extern const uint8_t kNotoSansEnd[] asm("_binary_xoreader_fonts_builtin_NotoSans_ttf_end");
extern const uint8_t kNotoSansItalic[] asm("_binary_xoreader_fonts_builtin_NotoSans_Italic_ttf_start");
extern const uint8_t kNotoSansItalicEnd[] asm("_binary_xoreader_fonts_builtin_NotoSans_Italic_ttf_end");
extern const uint8_t kNotoSansMono[] asm("_binary_xoreader_fonts_builtin_NotoSansMono_ttf_start");
extern const uint8_t kNotoSansMonoEnd[] asm("_binary_xoreader_fonts_builtin_NotoSansMono_ttf_end");
}
struct BuiltIn {
  const char* name;
  const uint8_t *data, *end;
  bool mono = false;
};
const BuiltIn kBuiltIns[] = {{"flash:NotoSans-Regular.ttf", kNotoSans, kNotoSansEnd}, {"flash:NotoSans-Italic.ttf", kNotoSansItalic, kNotoSansItalicEnd},
                             {"flash:NotoSansMono.ttf", kNotoSansMono, kNotoSansMonoEnd, true}};

// The fonts of the firmware: Noto Sans, or its letters for code.
void addBuiltIn(std::vector<xo::TtfSource>& sources, const bool mono) {
  for (const BuiltIn& font : kBuiltIns) {
    if (font.mono != mono) continue;
    xo::TtfSource s;
    xo::TtfFamily::describe(font.name + strlen(xoTtf::kBuiltIn), &s);
    s.path = font.name;
    s.size = static_cast<uint32_t>(font.end - font.data);
    s.mono = mono;
    sources.push_back(std::move(s));
  }
}

std::atomic<bool> gStopIndex{false}, gMakingIndex{false}, gMayStop{false};

class FlashTtfFile final : public xo::TtfFile {
 public:
  explicit FlashTtfFile(const BuiltIn& font) : font_(font) {}
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    const uint32_t bytes = size();
    if (offset > bytes) return -1;
    len = std::min(len, bytes - offset);
    memcpy(dst, font_.data + offset, len);
    return static_cast<int32_t>(len);
  }
  bool writeAt(uint32_t, const void*, uint32_t) override { return false; }
  uint32_t size() override { return static_cast<uint32_t>(font_.end - font_.data); }
  bool sync() override { return true; }

 private:
  const BuiltIn& font_;
};

class SdTtfStorage final : public xo::TtfStorage {
 public:
  SdTtfStorage(std::string dir, GfxRenderer& renderer) : dir_(std::move(dir)), renderer_(renderer) {}
  std::unique_ptr<xo::TtfFile> openFont(const std::string& path) override {
    for (const BuiltIn& font : kBuiltIns) {
      if (path == font.name) return std::unique_ptr<xo::TtfFile>(new (std::nothrow) FlashTtfFile(font));
    }
    HalFile f = Storage.open(path.c_str(), O_RDONLY);
    if (!f) return nullptr;
    f.markContiguous();
    return made(std::move(f));
  }
  std::unique_ptr<xo::TtfFile> open(const std::string& name, const bool create) override {
    const std::string path = dir_ + "/" + name;
    if (create) Storage.ensureDirectoryExists(dir_.c_str());
    return made(Storage.open(path.c_str(), create ? O_RDWR | O_CREAT | O_TRUNC : O_RDWR));
  }
  bool rename(const std::string& from, const std::string& to) override {
    const std::string target = dir_ + "/" + to;
    Storage.remove(target.c_str());
    return Storage.rename((dir_ + "/" + from).c_str(), target.c_str());
  }
  void progress(const uint32_t percent) override {
    if (percent == 0 && !quiet) GUI.drawPopup(renderer_, tr(STR_LOADING_POPUP));
  }
  // The layout tables of a font for the shaper: a copy in flash.
  const uint8_t* map(xo::TtfFile& file, uint32_t offset, uint32_t len, uint32_t key) override {
    struct From {
      xo::TtfFile* file;
      uint32_t offset;
    } from{&file, offset};
    return FlashBlobCache::acquire(
        key, len,
        [](void* ctx, uint32_t at, uint8_t* buf, uint32_t n) {
          const From& f = *static_cast<From*>(ctx);
          return f.file->readAt(f.offset + at, buf, n) == static_cast<int32_t>(n);
        },
        &from);
  }
  void unmap(const uint8_t* data) override { FlashBlobCache::release(const_cast<uint8_t*>(data)); }
  bool quiet = false;  // the frame buffer is lent

 private:
  static std::unique_ptr<xo::TtfFile> made(HalFile f) {
    if (!f) return nullptr;
    return std::unique_ptr<xo::TtfFile>(new (std::nothrow) SdTtfFile(std::move(f)));
  }
  std::string dir_;
  GfxRenderer& renderer_;
};

std::string folderOf(const std::string& fontDir) {
  uint32_t h = 2166136261u;
  for (const char c : fontDir) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
  char name[16];
  snprintf(name, sizeof(name), "%08x", static_cast<unsigned>(h));
  return std::string("/.crosspoint/xo/ttf/") + name;
}

}  // namespace

namespace xoTtf {

namespace {
std::vector<xo::TtfSource> fontsIn(const std::string& fontDir) {
  std::vector<xo::TtfSource> sources;
  if (fontDir.empty()) return sources;
  if (fontDir == kBuiltIn) {
    addBuiltIn(sources, false);
    addBuiltIn(sources, true);
    return sources;
  }
  // "/fonts/Bitter": the folder, or the files Bitter*.ttf in /fonts.
  HalFile dir = Storage.open(fontDir.c_str(), O_RDONLY);
  const size_t slash = fontDir.rfind('/');
  const bool loose = !dir || !dir.isDirectory();
  const std::string folder = loose && slash != std::string::npos ? fontDir.substr(0, slash) : fontDir;
  if (loose) dir = Storage.open(folder.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) return sources;
  for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[96] = {};
    f.getName(name, sizeof(name));
    xo::TtfSource s;
    if (f.isDirectory() || !xo::TtfFamily::describe(name, &s)) continue;
    if (loose) {
      xo::TtfName n;
      if (!xo::ttfName(name, &n) || n.family != fontDir.substr(slash + 1)) continue;
    }
    s.path = folder + "/" + name;
    s.size = static_cast<uint32_t>(f.fileSize());
    s.stamp = f.modificationTime();
    sources.push_back(std::move(s));
  }
  if (!sources.empty()) addBuiltIn(sources, true);
  return sources;
}
}  // namespace

static std::shared_ptr<xo::TtfFamily> openWith(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer, uint8_t* block,
                                               const size_t blockBytes) {
  std::vector<xo::TtfSource> sources = fontsIn(fontDir);
  if (sources.empty()) return nullptr;
  xo::TtfFamily::Memory memory;
  memory.left = []() -> size_t { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); };
  memory.largest = []() -> size_t { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); };
  memory.clockUs = []() -> uint32_t { return micros(); };
  memory.stop = []() { return gStopIndex.load(); };
  memory.block = block;
  memory.blockBytes = static_cast<uint32_t>(blockBytes);
  auto storage = std::make_shared<SdTtfStorage>(folderOf(fontDir), renderer);
  storage->quiet = block != nullptr;
  const Access before = gAccess;
  const size_t free = memory.left();
  std::string error;
  auto family = xo::TtfFamily::open(std::move(storage), std::move(sources), memory, weights, &error);
  if (!family) {
    LOG_ERR("XO", "[TTF] %s: %s", fontDir.c_str(), error.c_str());
    return nullptr;
  }
  LOG_INF("XO", "[TTF] %s: index %s %u ms, %u reads %u ms, %u writes %u ms, keeps %u B", fontDir.c_str(),
          family->stats().indexMs > 0 ? "made in" : "read,", static_cast<unsigned>(family->stats().indexMs), gAccess.reads - before.reads,
          (gAccess.readUs - before.readUs) / 1000, gAccess.writes - before.writes, (gAccess.writeUs - before.writeUs) / 1000,
          static_cast<unsigned>(free - memory.left()));
  return family;
}

std::shared_ptr<xo::TtfFamily> open(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer) {
  return openWith(fontDir, weights, renderer, nullptr, 0);
}

bool ready(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer) {
  std::vector<xo::TtfSource> sources = fontsIn(fontDir);
  return !sources.empty() && xo::TtfFamily::ready(std::make_shared<SdTtfStorage>(folderOf(fontDir), renderer), std::move(sources), weights);
}

std::vector<std::pair<std::string, uint32_t>> files(const std::string& fontDir) {
  std::vector<std::pair<std::string, uint32_t>> all;
  for (const auto& f : fontsIn(fontDir)) {
    if (!f.mono) all.push_back({f.path, f.size});
  }
  return all;
}

std::string regularFile(const std::string& fontDir) {
  std::vector<xo::TtfSource> fonts = fontsIn(fontDir);
  const xo::TtfSource* best = nullptr;
  for (const auto& f : fonts) {
    if (f.fallback || f.mono) continue;
    if (best == nullptr || f.style * 1000u + f.far < best->style * 1000u + best->far) best = &f;
  }
  return best != nullptr ? best->path : std::string();
}

uint32_t letters(HalFile& file, const uint32_t* letters, const int count, bool* shapes) {
  return xo::ttfLetters([&file](uint32_t at, void* dst, uint32_t len) { return file.seekSet(at) && file.read(dst, len) == static_cast<int>(len); },
                        static_cast<uint32_t>(file.fileSize()), letters, count, shapes);
}

bool makingIndex() { return gMakingIndex; }
void stopIndex() { gStopIndex = gMayStop.load(); }
bool indexStopped() { return gStopIndex; }

// "trying": the X4 is at work on the index of these fonts. It is still there after a
// start when the work never ended: the font stopped the X4, or somebody pressed Reset.
// So a bad font cannot stop each start for ever.
namespace {
struct Trying {
  uint32_t fonts;  // the names, sizes and times of the files: new files get a new chance
  uint32_t times;
};
Trying tried(const std::string& path) {
  Trying t{};
  HalFile f = Storage.open(path.c_str(), O_RDONLY);
  if (!f || f.read(&t, sizeof(t)) != static_cast<int>(sizeof(t))) return Trying{};
  return t;
}
void keep(const std::string& path, const Trying& t) {
  HalFile f = Storage.open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
  if (!f || f.write(&t, sizeof(t)) != sizeof(t)) LOG_ERR("XO", "[TTF] %s cannot be written", path.c_str());
}
uint32_t printOf(const std::vector<xo::TtfSource>& fonts) {
  uint32_t h = 2166136261u;
  const auto add = [&h](const void* data, size_t n) {
    for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(data)[i]) * 16777619u;
  };
  for (const auto& f : fonts) add(f.path.data(), f.path.size()), add(&f.size, sizeof(f.size)), add(&f.stamp, sizeof(f.stamp));
  return h;
}
}  // namespace

void makeIndexIfNew(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer) {
  gStopIndex = false;
  const std::vector<xo::TtfSource> fonts = fontsIn(fontDir);
  if (fonts.empty() || ready(fontDir, weights, renderer)) return;
  const std::string folder = folderOf(fontDir), note = folder + "/trying";
  Trying t = tried(note);
  const uint32_t print = printOf(fonts);
  if (t.fonts != print) t = {print, 0};
  if (t.times >= 2 && fontDir != kBuiltIn) {
    LOG_ERR("XO", "[TTF] %s stopped the device %u times: not tried again", fontDir.c_str(), static_cast<unsigned>(t.times));
    return;
  }
  ++t.times;
  Storage.ensureDirectoryExists(folder.c_str());
  keep(note, t);
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  // The panel keeps the message: the frame buffer holds the pages of the font.
  GfxRenderer::FrameBufferLoan loan(renderer);
  size_t size = 0;
  uint8_t* block = buildscratch::claim(32 * 1024, &size);
  gMayStop = fontDir != kBuiltIn;  // there is no other font behind it
  gMakingIndex = true;
  const auto family = openWith(fontDir, weights, renderer, block, size);
  gMakingIndex = false;
  if (block != nullptr) buildscratch::release(block);
  loan.end();
  Storage.remove(note.c_str());  // the X4 came to the end, with an index or without
}

void log(const xo::TtfFamily* family, const char* what) {
  static uint32_t drawn = 0, failed = 0, drawUs = 0, storeUs = 0;
  static Access before;
  if (family == nullptr) return;
  const auto& s = family->stats();
  if (s.drawn == drawn && gAccess.reads - before.reads > 20) {
    LOG_INF("XO", "[TTF] %s: known letters, %u reads %u ms", what, gAccess.reads - before.reads, (gAccess.readUs - before.readUs) / 1000);
  }
  if (s.drawn < drawn) drawn = failed = drawUs = storeUs = 0;  // another family
  if (s.drawn != drawn) {
    LOG_INF("XO", "[TTF] %s: %u letters drawn (%u not possible) in %u ms, stored in %u ms; %u reads %u ms, %u writes %u ms", what,
            s.drawn - drawn, s.failed - failed, (s.drawUs - drawUs) / 1000, (s.storeUs - storeUs) / 1000, gAccess.reads - before.reads,
            (gAccess.readUs - before.readUs) / 1000, gAccess.writes - before.writes, (gAccess.writeUs - before.writeUs) / 1000);
  }
  drawn = s.drawn;
  failed = s.failed;
  drawUs = s.drawUs;
  storeUs = s.storeUs;
  before = gAccess;
}

}  // namespace xoTtf

#endif  // XO_ENGINE
