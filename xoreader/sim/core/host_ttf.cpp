#include "host_ttf.h"

#include <dirent.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "TtfFamily.h"

namespace xo {
namespace {

class HostFile : public TtfFile {
 public:
  explicit HostFile(FILE* fp) : fp_(fp) {}
  ~HostFile() override { fclose(fp_); }
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    ++reads;
    if (fseek(fp_, static_cast<long>(offset), SEEK_SET) != 0) return -1;
    return static_cast<int32_t>(fread(dst, 1, len, fp_));
  }
  bool writeAt(uint32_t offset, const void* src, uint32_t len) override {
    return fseek(fp_, static_cast<long>(offset), SEEK_SET) == 0 && fwrite(src, 1, len, fp_) == len;
  }
  uint32_t size() override {
    fseek(fp_, 0, SEEK_END);
    return static_cast<uint32_t>(ftell(fp_));
  }
  bool sync() override { return fflush(fp_) == 0; }

 public:
  static inline uint32_t reads = 0;

 private:
  FILE* fp_;
};

}  // namespace
size_t (*hostMemoryLeft)() = nullptr;
namespace {

class HostTtfStorage : public TtfStorage {
 public:
  explicit HostTtfStorage(std::string dir) : dir_(std::move(dir)) {}
  std::unique_ptr<TtfFile> openFont(const std::string& path) override { return made(fopen(path.c_str(), "rb")); }
  std::unique_ptr<TtfFile> open(const std::string& name, bool create) override {
    return made(fopen((dir_ + "/" + name).c_str(), create ? "w+b" : "r+b"));
  }
  bool rename(const std::string& from, const std::string& to) override {
    return ::rename((dir_ + "/" + from).c_str(), (dir_ + "/" + to).c_str()) == 0;
  }
  // In a test with the memory of the X4 (tests/memory): it keeps these tables in flash.
  const uint8_t* map(TtfFile& file, uint32_t offset, uint32_t len, uint32_t) override {
    if (hostMemoryLeft == nullptr) return nullptr;
    auto* p = static_cast<uint8_t*>(malloc(len));
    if (p != nullptr && file.readAt(offset, p, len) == static_cast<int32_t>(len)) return p;
    free(p);
    return nullptr;
  }
  void unmap(const uint8_t* data) override { free(const_cast<uint8_t*>(data)); }

 private:
  static std::unique_ptr<TtfFile> made(FILE* fp) { return fp != nullptr ? std::make_unique<HostFile>(fp) : nullptr; }
  std::string dir_;
};

}  // namespace

std::shared_ptr<TtfFamily> openTtfDir(const std::string& dir, const std::string& cacheDir, std::string* error) {
  std::vector<TtfSource> sources;
  DIR* d = opendir(dir.c_str());
  if (d == nullptr) {
    *error = "cannot open font folder " + dir;
    return nullptr;
  }
  while (dirent* e = readdir(d)) {
    TtfSource s;
    if (!TtfFamily::describe(e->d_name, &s)) continue;
    s.path = dir + "/" + e->d_name;
    struct stat st;
    if (stat(s.path.c_str(), &st) == 0) s.size = static_cast<uint32_t>(st.st_size);
    sources.push_back(std::move(s));
  }
  closedir(d);
  if (sources.empty()) return nullptr;
  {  // the letters for code, as on the X4
    TtfSource mono;
    mono.path = std::string(__FILE__).substr(0, std::string(__FILE__).rfind('/')) + "/../../fonts/builtin/NotoSansMono.ttf";
    mono.mono = true;
    struct stat st;
    if (stat(mono.path.c_str(), &st) == 0) {
      mono.size = static_cast<uint32_t>(st.st_size);
      sources.push_back(std::move(mono));
    }
  }
  for (size_t at = 1; at <= cacheDir.size(); ++at) {
    if (at == cacheDir.size() || cacheDir[at] == '/') mkdir(cacheDir.substr(0, at).c_str(), 0755);
  }
  TtfFamily::Memory memory;
  memory.clockUs = []() -> uint32_t {
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  };
  if (getenv("XO_TTF_SMALL") != nullptr) {  // as on the X4 when a book opens
    memory.left = []() -> size_t { return 125 * 1024; };
    memory.largest = []() -> size_t { return 90 * 1024; };
    if (hostMemoryLeft != nullptr) {
      static uint8_t frame[48000];
      memory.left = hostMemoryLeft;
      memory.largest = []() -> size_t { return hostMemoryLeft() * 4 / 5; };
      memory.block = frame;
      memory.blockBytes = sizeof(frame);
    }
  }
  TtfFamily::Weights weights;
  if (const char* w = getenv("XO_TTF_WEIGHT")) weights.text = static_cast<uint16_t>(atoi(w));
  if (const char* w = getenv("XO_TTF_BOLD")) weights.bold = static_cast<uint16_t>(atoi(w));
  return TtfFamily::open(std::make_shared<HostTtfStorage>(cacheDir), std::move(sources), memory, weights, error);
}

bool loadTtfDir(CpFamily& family, const std::string& dir, const std::string& cacheDir, int readingPt, std::string* error) {
  const auto ttf = openTtfDir(dir, cacheDir, error);
  // A backup font closes when no page uses it, as on the X4.
  TtfFamily::Reopen reopen;
  if (family.backups() > 0) {
    reopen = [dir, cacheDir] {
      std::string e;
      return openTtfDir(dir, cacheDir, &e);
    };
  }
  if (ttf == nullptr || ttf->addTo(family, readingPt, std::move(reopen)) == 0) return false;
  family.addWordLists(dir);
  if (getenv("XO_TTF_TRACE") != nullptr) fprintf(stderr, "ttf: index made in %u ms, %u reads\n", ttf->stats().indexMs, HostFile::reads);
  return family.finish(error);
}

uint32_t hostTtfReads() { return HostFile::reads; }

}  // namespace xo
uint32_t hostReads() { return xo::hostTtfReads(); }
