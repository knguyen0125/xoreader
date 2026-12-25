// Where a cache file of the engine is in the cache folder of its book.
//
// On FAT, a search by name reads the folder from its start, and a name of more
// than 8.3 characters takes 2 to 3 entries. With 750 files in one folder, a
// search took 70-170 ms on the X4. So the many files go to folders of their
// own, with short lower case names (1 entry each):
//
//   s0012-198f7ff8.fibp   198f7ff8/0012.p     pages; a folder for each set of settings
//   s0012-198f7ff8.fibpb  198f7ff8/0012.pb
//   x_a8938ed7.bin        x7/a8938ed7.bin     unzipped files
//   n_bfb4c860.bin        x0/bfb4c860.idx     note indexes
//   img3_..._464x586.lvl  i3/<hash>.lvl       images
//
// The other files (one of each kind) stay in the book's folder.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace xo {

inline std::string cacheFilePath(const char* name) {
  const auto isHex = [](const char* p, int n) {
    for (int i = 0; i < n; ++i) {
      const char c = p[i];
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
  };
  const size_t length = strlen(name);
  const char* dash = strchr(name, '-');
  if (name[0] == 's' && dash != nullptr && dash - name >= 5 && isHex(name + 1, static_cast<int>(dash - name - 1)) &&
      length >= static_cast<size_t>(dash - name) + 14 && isHex(dash + 1, 8) && strncmp(dash + 9, ".fibp", 5) == 0) {
    return std::string(dash + 1, 8) + "/" + std::string(name + 1, dash) + ".p" + (dash + 14);
  }
  if ((name[0] == 'x' || name[0] == 'n') && name[1] == '_' && length == 14 && isHex(name + 2, 8) &&
      strcmp(name + 10, ".bin") == 0) {
    const char last = name[9];
    const int digit = last <= '9' ? last - '0' : last - 'a' + 10;
    return std::string("x") + static_cast<char>('0' + (digit & 7)) + "/" + std::string(name + 2, 8) +
           (name[0] == 'x' ? ".bin" : ".idx");
  }
  if (strncmp(name, "img3_", 5) == 0 && length > 9 && strcmp(name + length - 4, ".lvl") == 0) {
    uint32_t h = 2166136261u;
    for (const char* p = name; *p != '\0'; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
    char path[24];
    snprintf(path, sizeof(path), "i%u/%08x.lvl", static_cast<unsigned>(h & 7), static_cast<unsigned>(h));
    return path;
  }
  return name;
}

}  // namespace xo
