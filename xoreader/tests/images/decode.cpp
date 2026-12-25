// Decodes picture files as the engine does, for compare.py.
//   decode MEMORY < list     a line: FILE WIDTH HEIGHT OUT   (OUT: WIDTH * HEIGHT gray bytes)
// Writes for each line: the status, the rows, and the memory that it took.
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "epub/ZipCatalog.h"
#include "render/ImageRenderer.h"

using namespace freeink::book;

namespace {
struct File : BookSource {
  std::vector<uint8_t> data;
  int32_t readAt(uint64_t at, void* to, uint32_t n) override {
    if (at >= data.size()) return 0;
    if (n > data.size() - at) n = static_cast<uint32_t>(data.size() - at);
    memcpy(to, data.data() + at, n);
    return static_cast<int32_t>(n);
  }
  uint64_t size() const override { return data.size(); }
};
struct One : ZipCatalog {
  ZipEntry entry;
  const ZipEntry* find(const char*) const override { return &entry; }
  const ZipEntry* findByHash(uint32_t) const override { return &entry; }
};
struct Rows {
  std::vector<uint8_t> gray;
  uint32_t count = 0;
};
}  // namespace

int main(int argc, char** argv) {
  const size_t memory = argc > 1 ? static_cast<size_t>(atoi(argv[1])) : 48000;
  std::vector<max_align_t> block(memory / sizeof(max_align_t));
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string path, out;
    int w = 0, h = 0;
    std::getline(in, path, '\t');
    in >> w >> h >> out;
    File file;
    if (FILE* f = fopen(path.c_str(), "rb")) {
      uint8_t part[65536];
      for (size_t n; (n = fread(part, 1, sizeof(part), f)) > 0;) file.data.insert(file.data.end(), part, part + n);
      fclose(f);
    }
    One zip;
    zip.entry = ZipEntryReader::rawEntry(static_cast<uint32_t>(file.data.size()));
    Arena arena;
    arena.init(block.data(), memory);
    PageImage image{};
    image.href = "x";
    image.width = static_cast<uint16_t>(w);
    image.height = static_cast<uint16_t>(h);
    Rows rows;
    const BookStatus status = ImageRenderer::render(
        file, zip, image, arena,
        [](void* user, uint16_t, const uint8_t* gray, uint16_t width) {
          auto* r = static_cast<Rows*>(user);
          r->gray.insert(r->gray.end(), gray, gray + width);
          ++r->count;
          return true;
        },
        &rows);
    if (FILE* f = fopen(out.c_str(), "wb")) {
      fwrite(rows.gray.data(), 1, rows.gray.size(), f);
      fclose(f);
    }
    printf("%s %u %zu\n", bookStatusName(status), rows.count, arena.highWater());
    fflush(stdout);
  }
  return 0;
}
