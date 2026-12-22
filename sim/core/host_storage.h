// Host adapters for FreeInkBook's storage interfaces: an EPUB file on disk
// (BookSource) and a cache folder (CacheStorage). The device versions read
// the SD card; these read the computer's file system.
#pragma once

#include <BookStorage.h>

#include <cstdio>
#include <string>

namespace xo {

class HostFileSource : public freeink::book::BookSource {
 public:
  ~HostFileSource() override;
  bool open(const std::string& path);
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override;
  uint64_t size() const override { return size_; }

 private:
  FILE* file_ = nullptr;
  uint64_t size_ = 0;
};

class HostCacheStorage : public freeink::book::CacheStorage {
 public:
  // Creates `dir` (and its parents) when it does not exist.
  bool init(const std::string& dir);

  bool exists(const char* name) override;
  bool remove(const char* name) override;
  int64_t fileSize(const char* name) override;
  int32_t readAt(const char* name, uint32_t offset, void* dst, uint32_t len) override;
  bool beginWrite(const char* name) override;
  bool write(const void* data, uint32_t len) override;
  bool endWrite() override;
  int32_t readBackAt(uint32_t offset, void* dst, uint32_t len) override;
#if XO_ENGINE
  bool rewindWrite(uint32_t size) override;
  bool swapOut(uint32_t offset, const void* data, uint32_t len) override;
  bool swapIn(uint32_t offset, void* dst, uint32_t len) override;
#endif

 private:
  std::string path(const char* name) const { return dir_ + "/" + name; }
  std::string dir_;
  FILE* writeFile_ = nullptr;
#if XO_ENGINE
  std::string swap_;
#endif
};

}  // namespace xo
