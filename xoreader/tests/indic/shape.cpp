// Shapes words as the engine does. compare.py compares them with HarfBuzz.
// A folder with TTF fonts: XO_TTF_CACHE=DIR for its index, weights as in sim/core/host_ttf.cpp.
//   shape FONT_DIR SIZE_PX STYLE [LANGUAGE] < words   writes for each line "glyph:advance16:dx:dy ..." or "-"
#include <cstdio>
#include <iostream>
#include <string>

#include "CpFont.h"
#include "host_ttf.h"

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  xo::CpFamily family;
  std::string error, line;
  const char* cache = getenv("XO_TTF_CACHE");
  if (!(cache != nullptr && xo::loadTtfDir(family, argv[1], cache, 14, &error)) && !family.loadDir(argv[1], &error)) return std::cerr << error << "\n", 1;
  family.beginLayout();
  static freeink::book::ShapedGlyph glyphs[512];
  while (std::getline(std::cin, line)) {
    const int n = family.fine()->shape(line.data(), static_cast<uint32_t>(line.size()), 0, 0, argc > 4 ? argv[4] : "", static_cast<uint16_t>(atoi(argv[2])),
                                       static_cast<uint8_t>(atoi(argv[3])), glyphs, 512);
    if (n < 0) printf("-");
    for (int k = 0; k < n; ++k) printf("%s%u:%d:%d:%d", k > 0 ? " " : "", glyphs[k].glyph, glyphs[k].advance16, glyphs[k].dx, glyphs[k].dy);
    printf("\n");
  }
  return 0;
}
