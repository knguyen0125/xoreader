// Writes the tables of a TTF family as the engine sees them, for tests/ttf/compare.py:
//   ttf-dump FOLDER CACHE SIZE STYLE   lines "c <character> <advance>", "l <left> <right> <to>",
//                                      "k <left> <right> <value>" (kerning in 1/16 px)
//   ttf-dump FONT.cpfont - SIZE STYLE  the same for a .cpfont file
//   ttf-dump FOLDER CACHE rows STYLE   "r <pt> <character> <top> <bottom> <advance>" for 8 to 22 pt: the first and
//                                      the last row with black pixels, for tests/ttf/heights.py
//   ttf-dump FOLDER CACHE pictures STYLE   the pictures of the letters, for tests/ttf/distances.py
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "CpFont.h"
#include "TtfFamily.h"
#include "host_ttf.h"
#include <text/LetterKinds.h>

// The memory in use, and the most of it. gMost: what the X4 has, while an index is
// made. More fails there: std::nothrow gives nullptr, and all others stop the X4.
// Pointers have 8 bytes here, so the test is a little harder than the X4.
static size_t gNow = 0, gPeak = 0, gBase = 0, gMost = SIZE_MAX;
static bool gRefused = false;
void* operator new(size_t n, const std::nothrow_t&) noexcept {
  if (gMost != SIZE_MAX && gNow + n > gBase + gMost) {
    gRefused = true;
    return nullptr;
  }
  auto* p = static_cast<size_t*>(malloc(n + 16));
  *p = n;
  if ((gNow += n) > gPeak) gPeak = gNow;
  return reinterpret_cast<char*>(p) + 16;
}
void* operator new(size_t n) {
  void* p = operator new(n, std::nothrow);
  if (p == nullptr) {
    fprintf(stderr, "OUT OF MEMORY: %zu bytes, %zu in use\n", n, gNow - gBase);
    _Exit(9);
  }
  return p;
}
void* operator new[](size_t n) { return operator new(n); }
void* operator new[](size_t n, const std::nothrow_t& t) noexcept { return operator new(n, t); }
void operator delete(void* p) noexcept {
  if (p == nullptr) return;
  auto* q = reinterpret_cast<size_t*>(static_cast<char*>(p) - 16);
  gNow -= *q;
  free(q);
}
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }

namespace {
// Keeps what addFile gets, to read it as a file.
std::vector<uint8_t> all(FILE* f) {
  std::vector<uint8_t> d;
  uint8_t b[4096];
  for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) d.insert(d.end(), b, b + n);
  return d;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) return 2;
  if (const char* kb = getenv("XO_TTF_MEMORY")) {  // KB, for example 104
    gBase = gNow;
    gMost = static_cast<size_t>(atoi(kb)) * 1024;
    xo::hostMemoryLeft = []() -> size_t { return gBase + gMost > gNow ? gBase + gMost - gNow : 0; };
  }
  // ttf-dump FOLDER CACHE forms STYLE: "f <region> <vertical> <character> <glyph>", for tests/ttf/forms.py
  if (std::string(argv[3]) == "forms") {
    std::string error;
    const auto ttf = xo::openTtfDir(argv[1], argv[2], &error);
    if (ttf == nullptr) return fprintf(stderr, "%s\n", error.c_str()), 1;
    fprintf(stderr, "peak %zu KB\n", gPeak / 1024);
    const auto style = static_cast<uint32_t>(atoi(argv[4]));
    for (uint32_t region = 0; region < freeink::book::letterKinds::kRegions; ++region) {
      for (uint32_t cp = 0x20; cp < 0x30000; ++cp) {
        for (const bool upright : {false, true}) {
          if (!freeink::book::letterKinds::hasForms(cp)) continue;
          const int32_t at = ttf->indexOf(style, cp);
          const int32_t index = at >= 0 ? ttf->form(style, static_cast<uint32_t>(at), region, upright) : -1;
          if (index >= 0) printf("f %u %d %u %d\n", region, upright ? 1 : 0, cp, ttf->glyphAt(style, static_cast<uint32_t>(index)));
        }
      }
    }
    return 0;
  }
  if (const bool pictures = std::string(argv[3]) == "pictures"; pictures || std::string(argv[3]) == "rows") {
    const auto style = static_cast<uint8_t>(atoi(argv[4]));
    for (int pt = 8; pt <= 22; ++pt) {
      xo::CpFamily family;
      std::string error;
      if (!xo::loadTtfDir(family, argv[1], argv[2], pt, &error)) return fprintf(stderr, "%s\n", error.c_str()), 1;
      const auto px = static_cast<uint16_t>((pt * 150 + 36) / 72);
      auto* face = family.face(style);
      for (uint32_t cp = 0x21; cp < 0xEB0A; ++cp) {  // to the small capitals and the old-style figures
        if ((cp >= 0x250 && cp < 0x1E00) || (cp >= 0x1F00 && cp < 0xE800) || !face->hasGlyph(cp)) continue;
        const auto* g = face->rasterize(cp, px);
        if (g == nullptr || g->pixels == nullptr) continue;
        if (pictures) {  // "p <pt> <character> <width> <height> <x> <y> <levels 0 to 3>"
          if (g->width == 0 || (cp > 0x7E && !(cp >= 0xC0 && cp < 0x250) && !(cp >= 0x1E00 && cp < 0x1F00))) continue;
          printf("p %d %u %d %d %d %d ", pt, cp, g->width, g->height, g->xoff, g->yoff);
          for (int k = 0; k < g->width * g->height; ++k) putchar(g->pixels[k] == 0 ? '0' : g->pixels[k] < 128 ? '1' : g->pixels[k] < 200 ? '2' : '3');
          putchar('\n');
          continue;
        }
        int first = -1, last = -1;
        for (int y = 0; y < g->height; ++y) {
          for (int x = 0; x < g->width; ++x) {
            if (g->pixels[y * g->width + x] < 128) continue;
            if (first < 0) first = y;
            last = y;
          }
        }
        if (first >= 0) printf("r %d %u %d %d %d\n", pt, cp, -(g->yoff + first), -(g->yoff + last), family.fine()->advance16(cp, px, style));
      }
    }
    return 0;
  }
  const int size = atoi(argv[3]), style = atoi(argv[4]);
  xo::CpFamily family;
  std::string error;
  const std::string from = argv[1];
  if (from.size() > 7 && from.compare(from.size() - 7, 7, ".cpfont") == 0) {
    struct File : xo::FontFileSource {
      std::vector<uint8_t> d;
      int32_t readAt(uint32_t at, void* to, uint32_t n) override {
        if (at + n > d.size()) return -1;
        memcpy(to, d.data() + at, n);
        return static_cast<int32_t>(n);
      }
      uint32_t size() const override { return static_cast<uint32_t>(d.size()); }
    };
    auto file = std::make_unique<File>();
    FILE* f = fopen(argv[1], "rb");
    if (f == nullptr) return 1;
    file->d = all(f);
    fclose(f);
    if (!family.addFile("x_" + std::to_string(size), std::move(file)) || !family.finish(&error)) return 1;
  } else if (!xo::loadTtfDir(family, from, argv[2], size, &error)) {
    fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  fprintf(stderr, "peak %zu KB%s\n", (gPeak - gBase) / 1024, gRefused ? ", some memory was refused" : "");
  gMost = SIZE_MAX;
  const uint16_t px = static_cast<uint16_t>((size * 150 + 36) / 72);
  auto* fine = family.fine();
  auto* face = family.face(static_cast<uint8_t>(style));
  std::vector<uint32_t> cps;
  for (uint32_t cp = 1; cp < 0x30000; ++cp) {
    if (!face->hasGlyph(cp)) continue;
    cps.push_back(cp);
    printf("c %u %d\n", cp, fine->advance16(cp, px, static_cast<uint8_t>(style)));
  }
  std::vector<uint32_t> some;
  for (const uint32_t cp : cps) {
    if (cp < 0x250 || (cp >= 0x1E00 && cp < 0x1F00) || (cp >= 0x2000 && cp < 0x2070) || (cp >= 0x370 && cp < 0x530) || (cp >= 0xE800 && cp < 0xEA00)) some.push_back(cp);
  }
  for (const uint32_t l : some) {
    for (const uint32_t r : some) {
      if (const uint32_t to = l < 0x100 || (l & 0xFFF0) == 0xFB00 ? face->ligature(l, r, 0) : 0) printf("l %u %u %u\n", l, r, to);
      if (const int32_t v = fine->kerning16(l, r, px, static_cast<uint8_t>(style))) printf("k %u %u %d\n", l, r, v);
    }
  }
}
