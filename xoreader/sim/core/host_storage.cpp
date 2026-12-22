#include "host_storage.h"

#include <sys/stat.h>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace xo {

HostFileSource::~HostFileSource() {
  if (file_ != nullptr) fclose(file_);
}

bool HostFileSource::open(const std::string& path) {
  file_ = fopen(path.c_str(), "rb");
  if (file_ == nullptr) return false;
  fseeko(file_, 0, SEEK_END);
  size_ = static_cast<uint64_t>(ftello(file_));
  return true;
}

int32_t HostFileSource::readAt(uint64_t offset, void* dst, uint32_t len) {
  if (file_ == nullptr || fseeko(file_, static_cast<off_t>(offset), SEEK_SET) != 0) return -1;
  return static_cast<int32_t>(fread(dst, 1, len, file_));
}

bool HostCacheStorage::init(const std::string& dir) {
  dir_ = dir;
  std::string partial;
  for (size_t i = 0; i <= dir.size(); ++i) {
    if (i == dir.size() || dir[i] == '/') {
      if (!partial.empty()) mkdir(partial.c_str(), 0755);
    }
    if (i < dir.size()) partial += dir[i];
  }
  struct stat st;
  return stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool HostCacheStorage::exists(const char* name) {
  struct stat st;
  return stat(path(name).c_str(), &st) == 0;
}

bool HostCacheStorage::remove(const char* name) { return ::remove(path(name).c_str()) == 0; }

int64_t HostCacheStorage::fileSize(const char* name) {
  struct stat st;
  if (stat(path(name).c_str(), &st) != 0) return -1;
  return static_cast<int64_t>(st.st_size);
}

int32_t HostCacheStorage::readAt(const char* name, uint32_t offset, void* dst, uint32_t len) {
  FILE* f = fopen(path(name).c_str(), "rb");
  if (f == nullptr) return -1;
  int32_t n = -1;
  if (fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0) {
    n = static_cast<int32_t>(fread(dst, 1, len, f));
  }
  fclose(f);
  return n;
}

bool HostCacheStorage::beginWrite(const char* name) {
  if (writeFile_ != nullptr) return false;
  // Read-write so readBackAt() can serve pages while the chapter builds.
  const std::string file = path(name);
  writeFile_ = fopen(file.c_str(), "w+b");
  if (writeFile_ == nullptr) {  // the first file of its folder
    mkdir(file.substr(0, file.rfind('/')).c_str(), 0755);
    writeFile_ = fopen(file.c_str(), "w+b");
  }
  return writeFile_ != nullptr;
}

bool HostCacheStorage::write(const void* data, uint32_t len) {
  return writeFile_ != nullptr && fwrite(data, 1, len, writeFile_) == len;
}

bool HostCacheStorage::endWrite() {
  if (writeFile_ == nullptr) return false;
  const bool ok = fclose(writeFile_) == 0;
  writeFile_ = nullptr;
  return ok;
}

int32_t HostCacheStorage::readBackAt(uint32_t offset, void* dst, uint32_t len) {
  if (writeFile_ == nullptr) return -1;
  const off_t cursor = ftello(writeFile_);
  int32_t n = -1;
  if (fseeko(writeFile_, static_cast<off_t>(offset), SEEK_SET) == 0) {
    n = static_cast<int32_t>(fread(dst, 1, len, writeFile_));
  }
  fseeko(writeFile_, cursor, SEEK_SET);
  return n;
}

bool HostCacheStorage::rewindWrite(uint32_t size) {
  return writeFile_ != nullptr && fflush(writeFile_) == 0 && ftruncate(fileno(writeFile_), size) == 0 &&
         fseeko(writeFile_, static_cast<off_t>(size), SEEK_SET) == 0;
}

bool HostCacheStorage::swapOut(uint32_t offset, const void* data, uint32_t len) {
  if (getenv("XO_NO_SWAP") != nullptr) return false;  // test: a layout that cannot pause
  if (swap_.size() < offset + len) swap_.resize(offset + len);
  memcpy(&swap_[offset], data, len);
  return true;
}

bool HostCacheStorage::swapIn(uint32_t offset, void* dst, uint32_t len) {
  if (swap_.size() < offset + len) return false;
  memcpy(dst, swap_.data() + offset, len);
  return true;
}

}  // namespace xo
