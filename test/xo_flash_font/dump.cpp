// Writes the font in the firmware (Noto Sans, XoFlashFont.cpp) as .cpfont files,
// as the engine reads it on the X4, and does a check of each part.
//   dump OUT_DIR
#include <EpdFont.h>
#include <EpdFontFamily.h>
#include <builtinFonts/notosans_12_bold.h>
#include <builtinFonts/notosans_12_bolditalic.h>
#include <builtinFonts/notosans_12_italic.h>
#include <builtinFonts/notosans_12_regular.h>
#include <builtinFonts/notosans_14_bold.h>
#include <builtinFonts/notosans_14_bolditalic.h>
#include <builtinFonts/notosans_14_italic.h>
#include <builtinFonts/notosans_14_regular.h>
#include <builtinFonts/notosans_16_bold.h>
#include <builtinFonts/notosans_16_bolditalic.h>
#include <builtinFonts/notosans_16_italic.h>
#include <builtinFonts/notosans_16_regular.h>
#include <builtinFonts/notosans_18_bold.h>
#include <builtinFonts/notosans_18_bolditalic.h>
#include <builtinFonts/notosans_18_italic.h>
#include <builtinFonts/notosans_18_regular.h>

#include <cstdio>
#include <vector>

#include "../../src/activities/reader/XoFlashFont.cpp"

#define SIZE(pt)                                                                                               \
  static EpdFont r##pt(&notosans_##pt##_regular), b##pt(&notosans_##pt##_bold), i##pt(&notosans_##pt##_italic), \
      bi##pt(&notosans_##pt##_bolditalic);                                                                     \
  static EpdFontFamily f##pt(pt, &r##pt, &b##pt, &i##pt, &bi##pt);
SIZE(12) SIZE(14) SIZE(16) SIZE(18)

bool xo::CpFamily::addFile(const std::string&, std::unique_ptr<FontFileSource>) { return false; }  // not used here

extern "C" uint32_t uzlib_adler32(const void*, unsigned int, uint32_t) { return 0; }  // for zlib data only
extern "C" uint32_t uzlib_crc32(const void*, unsigned int, uint32_t) { return 0; }

static uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
static int gFaults = 0;
static void expect(bool ok, const char* what, int pt, int style) {
  if (!ok) printf("   %d pt, style %d: %s\n", pt, style, what), ++gFaults;
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const EpdFontFamily* const families[] = {&f12, &f14, &f16, &f18};
  auto images = std::make_shared<FontDecompressor>();
  if (!images->init()) return 1;
  for (uint8_t k = 0; k < 4; ++k) {
    const int pt = 12 + 2 * k;
    FlashFontFile file(*families[k], k, images);
    std::vector<uint8_t> out(32 + 4 * 32);
    expect(file.readAt(0, out.data(), 160) == 160, "no header", pt, 0);
    for (int s = 0; s < 4; ++s) {
      const std::vector<uint8_t> e(out.begin() + 32 + s * 32, out.begin() + 64 + s * 32);
      const uint32_t ranges = u32(&e[4]), glyphs = u32(&e[8]), from = u32(&e[24]);
      const uint32_t left = e[17] | e[18] << 8, right = e[19] | e[20] << 8;
      const uint32_t tables = ranges * 12 + glyphs * 16 + (left + right) * 3 + e[21] * e[22] + e[23] * 8u;
      std::vector<uint8_t> t(tables);
      for (uint32_t at = 0; at < tables; at += 509) {  // in odd pieces, as the engine reads
        const uint32_t n = std::min<uint32_t>(509, tables - at);
        expect(file.readAt(from + at, &t[at], n) == static_cast<int32_t>(n), "a table does not read", pt, s);
      }
      for (uint32_t r = 0, next = 0, seen = 0; r < ranges; ++r) {
        const uint32_t first = u32(&t[r * 12]), last = u32(&t[r * 12 + 4]);
        expect((r == 0 || first > next) && last >= first, "the ranges are not in order", pt, s);
        expect(u32(&t[r * 12 + 8]) + last - first < glyphs, "a range without glyphs", pt, s);
        next = last;
        seen += last - first + 1;
        if (r + 1 == ranges) expect(seen <= glyphs, "ranges use a glyph twice", pt, s);
      }
      for (uint32_t side = 0, at = ranges * 12 + glyphs * 16; side < 2; ++side) {
        const uint32_t n = side == 0 ? left : right;
        for (uint32_t i = 0, before = 0; i < n; ++i, at += 3) {
          const uint32_t cp = t[at] | t[at + 1] << 8;
          expect(i == 0 || cp > before, "the kerning classes are not in order", pt, s);
          expect(t[at + 2] <= e[21 + side], "a wrong kerning class", pt, s);
          before = cp;
        }
      }
      // The images, one after the other.
      std::vector<uint8_t> pictures;
      for (uint32_t g = 0; g < glyphs; ++g) {
        uint8_t* record = &t[ranges * 12 + g * 16];
        const uint32_t n = record[8] | record[9] << 8, at = static_cast<uint32_t>(pictures.size());
        expect(n == (record[0] * record[1] + 3u) / 4, "a wrong image length", pt, s);
        pictures.resize(at + n);
        if (n > 0) expect(file.readAt(from + tables + u32(record + 12), &pictures[at], n) == static_cast<int32_t>(n), "no image", pt, s);
        for (int b = 0; b < 4; ++b) record[12 + b] = static_cast<uint8_t>(at >> (8 * b));
      }
      const uint32_t start = static_cast<uint32_t>(out.size());
      for (int b = 0; b < 4; ++b) out[32 + s * 32 + 24 + b] = static_cast<uint8_t>(start >> (8 * b));
      out.insert(out.end(), t.begin(), t.end());
      out.insert(out.end(), pictures.begin(), pictures.end());
    }
    const std::string name = std::string(argv[1]) + "/NotoSans_" + std::to_string(pt) + ".cpfont";
    FILE* f = fopen(name.c_str(), "wb");
    if (f == nullptr || fwrite(out.data(), 1, out.size(), f) != out.size() || fclose(f) != 0) return 1;
  }
  printf("   the font in the firmware: 4 sizes, 4 styles, %d faults\n", gFaults);
  return gFaults > 0 ? 1 : 0;
}
