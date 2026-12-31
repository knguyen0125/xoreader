#include "XoCrossInk.h"

#include <HalStorage.h>

#include <cstring>

namespace xolib::crossInk {
namespace {

constexpr size_t kTrailer = 8, kMost = 400;

uint32_t u32(const uint8_t* p) {
  return p[0] | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

uint32_t crc32(const uint8_t* bytes, const size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

// The size of the fields of a version, 0: a version that did not exist when this was written.
size_t sizeOf(const uint8_t version, const bool all) {
  static constexpr uint8_t kAll[] = {13, 17, 159, 175};
  static constexpr uint8_t kBook[] = {11, 12, 16, 69, 73, 75, 91, 95, 99, 105};
  if (all) return version >= 1 && version <= sizeof(kAll) ? kAll[version - 1] : 0;
  return version >= 1 && version <= sizeof(kBook) ? kBook[version - 1] : 0;
}

// The copy with the most time: the counters only grow.
void better(Time& best, const Time& other) {
  if (other.found && (!best.found || other.seconds > best.seconds ||
                      (other.seconds == best.seconds && other.finished > best.finished))) {
    best = other;
  }
}

bool ends(const char* name, const char* end) {
  const size_t n = strlen(name), e = strlen(end);
  return n >= e && strcmp(name + n - e, end) == 0;
}

Time search(const std::string& folder, const char* start, const bool all) {
  Time best;
  if (!Storage.exists(folder.c_str())) return best;
  HalFile dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return best;
  }
  for (HalFile file = dir.openNextFile(); file; file = dir.openNextFile()) {
    char name[96] = "";
    file.getName(name, sizeof(name));
    if (!file.isDirectory() && strncmp(name, start, strlen(start)) == 0 && (ends(name, ".bin") || ends(name, ".bin.bak"))) {
      uint8_t bytes[kMost];
      const size_t size = file.fileSize();
      if (size <= sizeof(bytes) && file.read(bytes, size) == static_cast<int>(size)) better(best, read(bytes, size, all));
    }
    file.close();
  }
  dir.close();
  return best;
}

}  // namespace

Time read(const uint8_t* bytes, const size_t size, const bool all) {
  Time time;
  if (size < (all ? 13u : 11u) || size > kMost || bytes[0] == 0) return time;
  const size_t fields = sizeOf(bytes[0], all);
  const bool sum = size > kTrailer && u32(bytes + size - 4) == crc32(bytes, size - 4);
  // A known version with the right size, or a newer one that proves itself with its sum.
  if (size == fields + kTrailer || fields == 0) {
    if (!sum) return time;
  } else if (size != fields) {
    return time;
  }
  time.sessions = all ? u32(bytes + 1) : bytes[1] | static_cast<uint32_t>(bytes[2]) << 8;
  time.seconds = u32(bytes + (all ? 5 : 3));
  if (bytes[0] >= 2) time.finished = all ? u32(bytes + 13) : bytes[11] != 0 ? 1 : 0;
  // 20 years of reading without a break: that is no reading time.
  time.found = time.seconds < 20u * 365 * 24 * 3600 && time.sessions < 10000000 && time.finished < 100000;
  if (!time.found) time = {};
  return time;
}

Time allBooks() { return search("/.crosspoint", "global_stats", true); }
Time oneBook(const std::string& folder) { return search(folder, "stats", false); }

uint64_t folderNumber(const std::string& bookPath) {  // FNV-1a
  uint64_t hash = 14695981039346656037ull;
  for (const char c : bookPath) hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
  return hash;
}

}  // namespace xolib::crossInk
